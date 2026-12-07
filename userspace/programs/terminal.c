/* terminal - Pencerede calisan terminal.
 *
 * Icinde kabugu baslatir ve ona "KONSOL=terminal-<surec no>" ortam degiskenini
 * verir. Kabuk ve onun baslattigi programlar ekrana yazdiklarini (CON_WRITE)
 * ve klavye isteklerini (CON_READ_KEY) bu terminale mesajla gonderir.
 * Terminal metni hucrelere yerlestirir, ANSI renk kodlarini isler ve cizer.
 *
 * Fare tekerlegi ya da Shift+PgUp/PgDn ile eski satirlara bakilabilir.
 * Fareyle surukleyerek metin secilir (birakinca panoya kopyalanir);
 * Ctrl+Shift+C kopyalar, Ctrl+Shift+V ya da sag tik yapistirir.
 * Ctrl+C calisan programi durdurur.
 *
 * "terminal /bin/program arg..." kabuk yerine o programi calistirir; program
 * bitince pencere bir tusa basilana kadar acik kalir (dosya yoneticisi kullanir). */
#include <gui.h>
#include <pyos/console.h>

#define MAX_COLS  200
#define MAX_LINES 500             /* gecmis dahil */
#define PAD       8

struct cell { uint32_t cp, fg; };

static struct gui_window *win;
static struct cell (*lines)[MAX_COLS];   /* halka: MAX_LINES satir */
static int first, count;                  /* en eski satir ve toplam satir */
static int cols, rows;
static int cx, cy;                        /* imlec (ekran satiri, sutun) */
static int scroll;                        /* kac satir yukari bakiliyor (0 = en alt) */
static uint32_t fg = TH_TEXT;
static bool cursor_on = true, cursor_shown = true, focused = true;
static uint8_t dirty[256];                /* yeniden cizilecek ekran satirlari */
static bool all_dirty;
static long child;
static bool single, finished;          /* tek program kipi ve program bitti mi */

/* Bekleyen tus okumalari ve tus kuyrugu */
#define MAX_READERS 8
static struct ipc_msg readers[MAX_READERS];
static int nreaders;
struct key { uint32_t key; int mods; };
#define KEYQ 1024                         /* yapistirma icin genis */
static struct key keys[KEYQ];
static int khead, ktail;
static uint64_t dropped;                  /* gecmisin basindan atilan satir sayisi */

/* Secim: mutlak satir (dropped + mantiksal satir) ve sutun */
struct pos { int64_t line; int col; };
static struct pos sel_a, sel_b;
static bool selecting, has_sel;
static int intr_port = -1;                /* Ctrl+C haberi bekleyen kabuk (CON_INTR) */

static struct cell *line_at(int logical) { return lines[(first + logical) % MAX_LINES]; }
static struct cell *screen_line(int r) { return line_at(count - rows + r); }   /* imlec satirlari */
static void mark(int r) { if (r >= 0 && r < 256) dirty[r] = 1; }

static void clear_line(struct cell *l) { for (int i = 0; i < MAX_COLS; i++) l[i] = (struct cell){ 0, TH_TEXT }; }

static void new_line(void) {                 /* en alta bos satir ekle (gerekirse en eskisini at) */
    if (count < MAX_LINES) count++;
    else { first = (first + 1) % MAX_LINES; dropped++; }
    clear_line(line_at(count - 1));
    all_dirty = true;
}

static void line_feed(void) {
    cx = 0;
    if (cy < rows - 1) cy++;
    else new_line();
}

/* ---- ANSI kacis dizileri (cekirdek konsoluyla ayni alt kume) ---- */
static int      esc_state, esc_count;
static uint32_t esc_params[4];
static bool     esc_private;

static void sgr(uint32_t code) {
    switch (code) {
    case 0: case 39: fg = TH_TEXT; break;
    case 31: case 91: fg = TH_RED; break;
    case 32: case 92: fg = TH_GREEN; break;
    case 33: case 93: fg = TH_YELLOW; break;
    case 34: case 94: case 36: case 96: fg = TH_ACCENT; break;
    case 90: case 37: fg = TH_MUTED; break;
    case 97: fg = TH_TEXT; break;
    }
}

static void escape_final(uint32_t ch) {
    int n = esc_count ? (int)esc_params[0] : 0;
    switch (ch) {
    case 'm':
        if (!esc_count) sgr(0);
        for (int i = 0; i < esc_count; i++) sgr(esc_params[i]);
        break;
    case 'J':
        if (n == 2) { for (int r = 0; r < rows; r++) clear_line(screen_line(r)); cx = cy = 0; all_dirty = true; }
        break;
    case 'K':
        for (int x = cx; x < cols; x++) screen_line(cy)[x] = (struct cell){ 0, fg };
        mark(cy);
        break;
    case 'D': cx -= n ? n : 1; if (cx < 0) cx = 0; break;
    case 'C': cx += n ? n : 1; if (cx >= cols) cx = cols - 1; break;
    case 'H':
        cy = esc_count >= 1 && esc_params[0] ? (int)esc_params[0] - 1 : 0;
        cx = esc_count >= 2 && esc_params[1] ? (int)esc_params[1] - 1 : 0;
        if (cy >= rows) cy = rows - 1;
        if (cx >= cols) cx = cols - 1;
        break;
    case 'h': case 'l':
        if (esc_private && n == 25) cursor_shown = ch == 'h';
        break;
    }
}

static bool escape_feed(uint32_t ch) {
    if (esc_state == 0) {
        if (ch != 0x1B) return false;
        esc_state = 1;
        return true;
    }
    if (esc_state == 1) {
        if (ch == '[') { esc_state = 2; esc_count = 0; esc_private = false; esc_params[0] = 0; }
        else esc_state = 0;
        return true;
    }
    if (ch == '?' && esc_count == 0 && !esc_params[0]) { esc_private = true; return true; }
    if (ch >= '0' && ch <= '9') {
        if (!esc_count) esc_count = 1;
        if (esc_count <= 4) esc_params[esc_count - 1] = esc_params[esc_count - 1] * 10 + (ch - '0');
        return true;
    }
    if (ch == ';') {
        if (!esc_count) esc_count = 1;
        if (esc_count < 4) esc_params[esc_count++] = 0;
        return true;
    }
    esc_state = 0;
    escape_final(ch);
    return true;
}

static void put(uint32_t ch) {
    if (escape_feed(ch)) return;
    switch (ch) {
    case '\n': mark(cy); line_feed(); mark(cy); return;
    case '\r': cx = 0; return;
    case '\t': do put(' '); while (cx % 4); return;
    case '\b':
        if (cx > 0) cx--;
        else if (cy > 0) { cy--; cx = cols - 1; }
        screen_line(cy)[cx] = (struct cell){ 0, fg };
        mark(cy);
        return;
    case 7: return;                           /* zil */
    }
    if (ch < 0x20) return;
    if (cx >= cols) line_feed();
    screen_line(cy)[cx++] = (struct cell){ ch, fg };
    mark(cy);
}

static void write_text(const char *s, size_t n) {
    const char *end = s + n;
    while (s < end && *s) put(utf8_decode(&s));
    if (scroll) { scroll = 0; all_dirty = true; }   /* yeni cikti: en alta don */
}

/* ---- Secim ve pano ---- */

static void scroll_by(int n);
static void serve_readers(void);

static bool pos_less(struct pos a, struct pos b) { return a.line < b.line || (a.line == b.line && a.col < b.col); }

static void sel_order(struct pos *a, struct pos *b) {
    *a = sel_a; *b = sel_b;
    if (pos_less(*b, *a)) { struct pos t = *a; *a = *b; *b = t; }
}

static bool selected(int64_t line, int col) {
    if (!has_sel) return false;
    struct pos a, b;
    sel_order(&a, &b);
    struct pos p = { line, col };
    return !pos_less(p, a) && pos_less(p, b);
}

static struct pos pos_at(int x, int y) {          /* pencere koordinati -> metin konumu */
    int r = (y - PAD / 2) / FONT_H, c = (x - PAD + FONT_W / 2) / FONT_W;
    if (r < 0) r = 0;
    if (r >= rows) r = rows - 1;
    if (c < 0) c = 0;
    if (c > cols) c = cols;
    return (struct pos){ (int64_t)dropped + count - rows + r - scroll, c };
}

static void copy_selection(void) {
    if (!has_sel) return;
    struct pos a, b;
    sel_order(&a, &b);
    if (a.line < (int64_t)dropped) a = (struct pos){ (int64_t)dropped, 0 };   /* gecmisten dusmus */
    size_t cap = (size_t)(b.line - a.line + 1) * (MAX_COLS * 4 + 1) + 1, n = 0;
    char *buf = malloc(cap);
    if (!buf) return;
    for (int64_t ln = a.line; ln <= b.line; ln++) {
        struct cell *l = line_at((int)(ln - (int64_t)dropped));
        int from = ln == a.line ? a.col : 0, to = ln == b.line ? b.col : cols;
        int last = to;                            /* satir sonundaki bosluklari alma */
        while (last > from && (!l[last - 1].cp || l[last - 1].cp == ' ')) last--;
        for (int x = from; x < last; x++) n += utf8_encode(l[x].cp ? l[x].cp : ' ', buf + n);
        if (ln < b.line) buf[n++] = '\n';
    }
    if (n) gui_clip_set(buf, n);
    free(buf);
}

static void push_key(uint32_t key, int mods) {
    if ((khead + 1) % KEYQ != ktail) { keys[khead] = (struct key){ key, mods }; khead = (khead + 1) % KEYQ; }
}

static void paste(void) {
    size_t n;
    char *t = gui_clip_get(&n);
    if (!t) return;
    for (const char *p = t, *end = t + n; p < end && *p; ) {
        uint32_t cp = utf8_decode(&p);
        if (cp == '\n') push_key(KEY_ENTER, 0);
        else if (cp == '\t') push_key(KEY_TAB, 0);
        else if (cp >= 0x20) push_key(cp, 0);
    }
    free(t);
    scroll_by(-scroll);
    serve_readers();
}

/* ---- Cizim ---- */

static void draw_row(int r) {
    struct canvas *c = &win->c;
    int y = PAD / 2 + r * FONT_H;
    gfx_fill(c, 0, y, win->w, FONT_H, RGB(0x12, 0x14, 0x19));
    int logical = count - rows + r - scroll;
    struct cell *l = line_at(logical);
    if (has_sel)
        for (int x = 0; x < cols; x++)
            if (selected((int64_t)dropped + logical, x)) gfx_fill(c, PAD + x * FONT_W, y, FONT_W, FONT_H, TH_SELECT);
    for (int x = 0; x < cols; x++)
        if (l[x].cp && l[x].cp != ' ') gfx_glyph(c, PAD + x * FONT_W, y, l[x].cp, l[x].fg);
    if (r == cy && !scroll && cursor_shown && cursor_on && cx < cols) {
        if (focused) gfx_fill(c, PAD + cx * FONT_W, y + FONT_H - 3, FONT_W, 2, TH_ACCENT);
        else gfx_frame(c, PAD + cx * FONT_W, y, FONT_W, FONT_H, TH_MUTED);
    }
}

static void render(void) {
    struct canvas *c = &win->c;
    if (all_dirty) {
        gfx_fill(c, 0, 0, win->w, win->h, RGB(0x12, 0x14, 0x19));
        for (int r = 0; r < rows; r++) draw_row(r);
        if (scroll) {                            /* gecmise bakiliyor: sag ustte bilgi */
            char info[48];
            snprintf(info, sizeof info, " %d satır yukarıda ", scroll);
            int w = gfx_text_width(info);
            gfx_round(c, win->w - w - 12, 6, w + 4, FONT_H + 4, 4, TH_PANEL);
            gfx_text(c, win->w - w - 10, 8, info, TH_YELLOW);
        }
        gui_flush(win);
    } else {
        int lo = -1, hi = -1;
        for (int r = 0; r < rows; r++) if (dirty[r]) { draw_row(r); if (lo < 0) lo = r; hi = r; }
        if (lo >= 0) gui_update(win, 0, PAD / 2 + lo * FONT_H, win->w, (hi - lo + 1) * FONT_H);
    }
    all_dirty = false;
    memset(dirty, 0, sizeof dirty);
}

static void set_size(int w, int h) {
    int nc = (w - 2 * PAD) / FONT_W, nr = (h - PAD) / FONT_H;
    if (nc > MAX_COLS) nc = MAX_COLS;
    if (nc < 10) nc = 10;
    if (nr > 250) nr = 250;
    if (nr < 3) nr = 3;
    /* Satir sayisi degisince imlec ayni metin satirinda kalsin */
    int cursor_line = count - rows + cy;
    while (count < nr) { count++; clear_line(line_at(count - 1)); }
    cols = nc; rows = nr;
    cy = cursor_line - (count - rows);
    if (cy < 0) cy = 0;
    if (cy >= rows) cy = rows - 1;
    if (cx >= cols) cx = cols - 1;
    all_dirty = true;
}

/* ---- Tus okuma istekleri ---- */

static void serve_readers(void) {
    while (nreaders > 0 && khead != ktail) {
        struct key k = keys[ktail];
        struct ipc_msg r;
        msg_init(&r, CON_READ_KEY);
        r.arg[0] = k.key; r.arg[1] = k.mods;
        /* Okuyan program durdurulduysa cevap gitmez: tus siradaki okuyucuya kalsin. */
        if (ipc_reply(&readers[0], &r) == 0) ktail = (ktail + 1) % KEYQ;
        for (int i = 1; i < nreaders; i++) readers[i - 1] = readers[i];
        nreaders--;
    }
}

static void handle_request(struct ipc_msg *m) {
    struct ipc_msg r;
    msg_init(&r, m->type);
    switch (m->type) {
    case CON_WRITE:
        write_text((const char *)m->data, m->length < IPC_DATA_MAX ? m->length : IPC_DATA_MAX);
        r.arg[0] = m->length;
        break;
    case CON_READ_KEY:
        if (nreaders < MAX_READERS) { readers[nreaders++] = *m; m->reply = -1; serve_readers(); return; }
        r.arg[0] = -E_AGAIN;
        break;
    case CON_SIZE:
        r.arg[0] = cols; r.arg[1] = rows;
        break;
    case CON_INTR:
        if (intr_port >= 0) handle_close(intr_port);
        intr_port = m->cap;                  /* yoksa -1: birakildi */
        m->cap = -1;
        break;
    default:
        r.arg[0] = -E_NOSYS;
    }
    if (m->reply >= 0) ipc_reply(m, &r);
    if (m->cap >= 0) handle_close(m->cap);
}

static void scroll_by(int n) {
    int max = count - rows;
    int s = scroll + n;
    if (s < 0) s = 0;
    if (s > max) s = max;
    if (s != scroll) { scroll = s; all_dirty = true; }
}

/* Ctrl+C: calisan programi durdur. Kabuk program calistirirken bir port verir
 * (CON_INTR); ona haber veririz, programi o durdurur. Tek program kipinde
 * programi biz baslattik: dogrudan durdururuz. */
static bool ctrl_c(struct gui_event *ev) {
    if (!(ev->mods & MOD_CTRL) || (ev->mods & (MOD_ALT | MOD_SHIFT)) || (ev->key != 'c' && ev->key != 'C'))
        return false;
    scroll_by(-scroll);
    if (intr_port >= 0) {
        struct ipc_msg m;
        msg_init(&m, CON_INTR_EVENT);
        if (port_send_nb(intr_port, &m) == 0) return true;
        handle_close(intr_port);
        intr_port = -1;
    }
    if (single && !finished && child != getpid()) { kill(child); return true; }
    return false;                            /* kabuk satir okuyor: satiri iptal etsin */
}

static void handle_event(struct gui_event *ev) {
    switch (ev->type) {
    case GUI_EV_CLOSE:
        if (child != getpid()) kill(child);      /* kabuk ve calistirdigi her sey kapansin */
        exit(0);
    case GUI_EV_KEY:
        if (!ev->pressed) break;
        if (finished) exit(0);
        if ((ev->mods & MOD_SHIFT) && ev->key == KEY_PAGE_UP)   { scroll_by(rows / 2); break; }
        if ((ev->mods & MOD_SHIFT) && ev->key == KEY_PAGE_DOWN) { scroll_by(-rows / 2); break; }
        if ((ev->mods & MOD_CTRL) && (ev->mods & MOD_SHIFT) && (ev->key == 'C' || ev->key == 'c')) { copy_selection(); break; }
        if ((ev->mods & MOD_CTRL) && (ev->mods & MOD_SHIFT) && (ev->key == 'V' || ev->key == 'v')) { paste(); break; }
        if (ctrl_c(ev)) break;
        push_key(ev->key, ev->mods);
        serve_readers();
        break;
    case GUI_EV_MOUSE:
        if (ev->kind == GUI_MOUSE_WHEEL) scroll_by(-ev->wheel * 3);
        else if (ev->kind == GUI_MOUSE_DOWN && (ev->buttons & MOUSE_RIGHT)) paste();
        else if (ev->kind == GUI_MOUSE_DOWN && (ev->buttons & MOUSE_LEFT)) {
            sel_a = sel_b = pos_at(ev->x, ev->y);
            selecting = true;
            if (has_sel) { has_sel = false; all_dirty = true; }
        } else if (ev->kind == GUI_MOUSE_MOVE && selecting && (ev->buttons & MOUSE_LEFT)) {
            if (ev->y < 0) scroll_by(1);
            if (ev->y >= win->h) scroll_by(-1);
            sel_b = pos_at(ev->x, ev->y);
            has_sel = pos_less(sel_a, sel_b) || pos_less(sel_b, sel_a);
            all_dirty = true;
        } else if (ev->kind == GUI_MOUSE_UP && selecting) {
            selecting = false;
            copy_selection();                    /* secilen hemen panoya: sag tikla yapistirilir */
        }
        break;
    case GUI_EV_FOCUS:
        focused = ev->focus;
        mark(cy);
        break;
    case GUI_EV_RESIZE:
        if (gui_resize(win, ev->w, ev->h) == 0) set_size(win->w, win->h);
        break;
    case GUI_EV_TIMER:
        if (!finished && !proc_alive(child)) {
            if (!single) exit(0);                /* kabuk bitti: pencereyi kapat */
            finished = true;
            const char *msg = "\n\033[90m[program bitti — kapatmak için bir tuşa basın]\033[0m";
            write_text(msg, strlen(msg));
        }
        cursor_on = !cursor_on || !focused;
        mark(cy);
        break;
    case GUI_EV_OTHER:
        handle_request(&ev->msg);
        break;
    }
}

int main(int argc, char **argv) {
    if (gui_init() < 0) { printf("terminal: pencere sunucusu yok\n"); return 1; }
    lines = calloc(MAX_LINES, sizeof *lines);
    if (!lines) return 1;
    int w = 90 * FONT_W + 2 * PAD, h = 28 * FONT_H + PAD;
    win = gui_open("Terminal", w, h, GUI_RESIZABLE);
    if (!win) { printf("terminal: pencere açılamadı\n"); return 1; }
    for (int i = 0; i < MAX_LINES; i++) clear_line(lines[i]);
    count = 0;
    set_size(win->w, win->h);

    /* Bu terminali bir adla kaydet ve kabugu baslat */
    char name[32], konsol[48];
    snprintf(name, sizeof name, "terminal-%ld", getpid());
    if (name_register(name, gui_port()) < 0) { printf("terminal: kayıt başarısız\n"); return 1; }
    snprintf(konsol, sizeof konsol, "KONSOL=%s", name);
    const char *cwd = getenv("PWD");
    char pwd[FS_PATH_MAX + 8];
    snprintf(pwd, sizeof pwd, "PWD=%s", cwd ? cwd : "/");
    char *shell_argv[] = { "kabuk", NULL };
    char *extra[] = { konsol, pwd, NULL };
    single = argc > 1;
    if (single) {
        const char *base = strrchr(argv[1], '/');
        char t[64];
        snprintf(t, sizeof t, "Terminal — %s", base ? base + 1 : argv[1]);
        gui_title(win, t);
        child = spawn_program(argv[1], argv + 1, extra);
    } else {
        child = spawn_program("/bin/kabuk", shell_argv, extra);
    }
    if (child < 0) {
        char msg[96];
        int n = snprintf(msg, sizeof msg, "\033[31m%s başlatılamadı: %s\033[0m\n", single ? argv[1] : "kabuk", strerror((int)-child));
        write_text(msg, (size_t)n);
        child = getpid();                        /* pencere acik kalsin */
    }
    render();
    gui_timer(500, 500);

    for (;;) {
        struct gui_event ev;
        if (gui_wait(&ev) < 0) continue;
        handle_event(&ev);
        for (int n = 0; n < 256 && gui_poll(&ev) == 0; n++) handle_event(&ev);   /* birikenleri isle */
        render();
    }
}

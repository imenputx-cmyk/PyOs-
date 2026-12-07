/* editor - Not Defteri: basit metin duzenleyici.
 *
 * Kullanim: editor [dosya]
 * Klavye: oklar, Home/End, PgUp/PgDn, Ctrl+Home/End, Enter, Geri, Delete, Tab.
 *         Shift + yon tuslari secer, Ctrl+A hepsini secer.
 *         Ctrl+C kopyala, Ctrl+X kes, Ctrl+V yapistir (pano tum uygulamalarla ortak).
 *         Ctrl+S kaydet, Ctrl+Q kapat.
 * Fare:   tiklanan yere imleci koyar, surukleyerek secer, cift tik kelimeyi secer,
 *         tekerlek kaydirir.
 *
 * Metin satir satir tutulur: her satir UTF-8 baytlardan olusan bir dizidir.
 * Imlecin yeri "satir + bayt konumu"dur; ekranda kacinci sutun oldugu,
 * satirin basindan o konuma kadar kac karakter oldugu sayilarak bulunur. */
#include <gui.h>

#define BAR_H    34
#define STATUS_H 26
#define GUTTER   (6 * FONT_W)
#define LEFT     (GUTTER + 10)

struct line { char *s; int len, cap; };

static struct gui_window *win;
static struct line *lines;
static int nlines, cap_lines;
static int cur_line, cur_byte, want_col;      /* imlec; want_col: yukari/asagida korunan sutun */
static int top, left;                         /* kaydirma: ilk gorunen satir ve sutun */
static char path[FS_PATH_MAX];
static bool modified;
static char message[128];
static long message_until;

enum { MODE_EDIT, MODE_SAVE_AS, MODE_ASK_QUIT };
static int  mode;
static char input[FS_PATH_MAX];
static int  input_len;
static bool quit_after_save;

/* Secim: "capa" (sel_line, sel_byte) ile imlec arasi. */
static bool sel;
static int  sel_line, sel_byte;
static bool dragging;

/* ---- Satirlar ---- */

static bool reserve(struct line *l, int need) {
    if (need <= l->cap) return true;
    int nc = l->cap ? l->cap * 2 : 32;
    while (nc < need) nc *= 2;
    char *n = realloc(l->s, (size_t)nc);
    if (!n) return false;
    l->s = n; l->cap = nc;
    return true;
}

static bool insert_line(int at, const char *s, int len) {
    if (nlines == cap_lines) {
        int nc = cap_lines ? cap_lines * 2 : 64;
        struct line *n = realloc(lines, (size_t)nc * sizeof *n);
        if (!n) return false;
        lines = n; cap_lines = nc;
    }
    memmove(&lines[at + 1], &lines[at], (size_t)(nlines - at) * sizeof *lines);
    lines[at] = (struct line){ NULL, 0, 0 };
    nlines++;
    if (len && reserve(&lines[at], len)) { memcpy(lines[at].s, s, (size_t)len); lines[at].len = len; }
    return true;
}

static void delete_line(int at) {
    free(lines[at].s);
    memmove(&lines[at], &lines[at + 1], (size_t)(nlines - at - 1) * sizeof *lines);
    nlines--;
}

static int col_of(const struct line *l, int byte) {     /* bayt konumu -> karakter sutunu */
    int col = 0;
    for (int i = 0; i < byte && i < l->len; i++) if ((l->s[i] & 0xC0) != 0x80) col++;
    return col;
}

static int byte_of(const struct line *l, int col) {     /* sutun -> bayt konumu */
    int i = 0;
    while (i < l->len && col > 0) {
        i++;
        while (i < l->len && (l->s[i] & 0xC0) == 0x80) i++;
        col--;
    }
    return i;
}

/* ---- Dosya ---- */

static void set_message(const char *m) {
    strncpy_safe(message, m, sizeof message);
    message_until = uptime_ms() + 4000;
}

static void update_title(void) {
    char t[160];
    const char *base = path[0] ? strrchr(path, '/') : NULL;
    snprintf(t, sizeof t, "%s%s — Not Defteri", modified ? "• " : "", path[0] ? (base ? base + 1 : path) : "Adsız");
    gui_title(win, t);
}

static void load(const char *p) {
    int fd = open(p, O_RDONLY);
    if (fd < 0) {
        if (errno == E_NOENT) { set_message("Yeni dosya: kaydedince oluşturulacak"); return; }
        char m[128]; snprintf(m, sizeof m, "Açılamadı: %s", strerror(errno)); set_message(m);
        return;
    }
    struct stat st;
    fstat(fd, &st);
    char *buf = malloc(st.st_size + 1);
    long n = buf ? read(fd, buf, st.st_size) : -1;
    close(fd);
    if (n < 0) { free(buf); set_message("Okunamadı"); return; }
    nlines = 0;
    long start = 0;
    for (long i = 0; i <= n; i++) {
        if (i < n && buf[i] != '\n') continue;
        long len = i - start;
        if (len && buf[start + len - 1] == '\r') len--;
        /* sekmeleri 4 bosluga cevir */
        char *tmp = malloc((size_t)len * 4 + 1);
        int k = 0;
        for (long j = 0; j < len; j++) {
            if (buf[start + j] == '\t') { do tmp[k++] = ' '; while (k % 4); }
            else tmp[k++] = buf[start + j];
        }
        if (i < n || len) insert_line(nlines, tmp, k);
        free(tmp);
        start = i + 1;
    }
    free(buf);
    if (!nlines) insert_line(0, "", 0);
    char m[160];
    snprintf(m, sizeof m, "%d satır okundu", nlines);
    set_message(m);
}

static bool save(void) {
    if (!path[0]) return false;
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) { char m[128]; snprintf(m, sizeof m, "Kaydedilemedi: %s", strerror(errno)); set_message(m); return false; }
    long total = 0;
    for (int i = 0; i < nlines; i++) total += lines[i].len + 1;
    char *buf = malloc((size_t)total + 1);
    long k = 0;
    for (int i = 0; i < nlines && buf; i++) {
        memcpy(buf + k, lines[i].s, (size_t)lines[i].len);
        k += lines[i].len;
        buf[k++] = '\n';
    }
    long w = buf ? write(fd, buf, (size_t)k) : -1;
    close(fd);
    free(buf);
    if (w != k) { set_message("Kaydedilemedi: disk dolu olabilir"); return false; }
    modified = false;
    char m[FS_PATH_MAX + 32];
    snprintf(m, sizeof m, "Kaydedildi: %s (%ld bayt)", path, k);
    set_message(m);
    update_title();
    return true;
}

/* ---- Duzenleme ---- */

static void mark_modified(void) { if (!modified) { modified = true; update_title(); } }

static void insert_text(const char *s, int n) {
    struct line *l = &lines[cur_line];
    if (!reserve(l, l->len + n)) return;
    memmove(l->s + cur_byte + n, l->s + cur_byte, (size_t)(l->len - cur_byte));
    memcpy(l->s + cur_byte, s, (size_t)n);
    l->len += n;
    cur_byte += n;
    mark_modified();
}

static void split_line(void) {
    struct line *l = &lines[cur_line];
    /* girintiyi koru */
    int indent = 0;
    while (indent < l->len && indent < cur_byte && l->s[indent] == ' ') indent++;
    char *rest = l->s + cur_byte;
    int rest_len = l->len - cur_byte;
    char *tmp = malloc((size_t)(rest_len + indent) + 1);
    memset(tmp, ' ', (size_t)indent);
    memcpy(tmp + indent, rest, (size_t)rest_len);
    l->len = cur_byte;
    insert_line(cur_line + 1, tmp, rest_len + indent);
    free(tmp);
    cur_line++;
    cur_byte = indent;
    mark_modified();
}

static void backspace(void) {
    if (cur_byte > 0) {
        struct line *l = &lines[cur_line];
        int start = cur_byte - 1;
        while (start > 0 && (l->s[start] & 0xC0) == 0x80) start--;
        memmove(l->s + start, l->s + cur_byte, (size_t)(l->len - cur_byte));
        l->len -= cur_byte - start;
        cur_byte = start;
    } else if (cur_line > 0) {
        struct line *prev = &lines[cur_line - 1], *l = &lines[cur_line];
        int at = prev->len;
        if (!reserve(prev, prev->len + l->len)) return;
        memcpy(prev->s + prev->len, l->s, (size_t)l->len);
        prev->len += l->len;
        delete_line(cur_line);
        cur_line--;
        cur_byte = at;
    } else return;
    mark_modified();
}

static void delete_forward(void) {
    struct line *l = &lines[cur_line];
    if (cur_byte < l->len) {
        int end = cur_byte + 1;
        while (end < l->len && (l->s[end] & 0xC0) == 0x80) end++;
        memmove(l->s + cur_byte, l->s + end, (size_t)(l->len - end));
        l->len -= end - cur_byte;
    } else if (cur_line + 1 < nlines) {
        struct line *next = &lines[cur_line + 1];
        if (!reserve(l, l->len + next->len)) return;
        memcpy(l->s + l->len, next->s, (size_t)next->len);
        l->len += next->len;
        delete_line(cur_line + 1);
    } else return;
    mark_modified();
}

/* ---- Secim ve pano ---- */

static bool has_selection(void) { return sel && (sel_line != cur_line || sel_byte != cur_byte); }

static void start_selection(void) { if (!sel) { sel = true; sel_line = cur_line; sel_byte = cur_byte; } }

/* Secimin basi (l1, b1) ve sonu (l2, b2), metindeki sirayla */
static void sel_bounds(int *l1, int *b1, int *l2, int *b2) {
    bool anchor_first = sel_line < cur_line || (sel_line == cur_line && sel_byte < cur_byte);
    if (anchor_first) { *l1 = sel_line; *b1 = sel_byte; *l2 = cur_line; *b2 = cur_byte; }
    else              { *l1 = cur_line; *b1 = cur_byte; *l2 = sel_line; *b2 = sel_byte; }
}

static char *selection_text(size_t *out_len) {
    int l1, b1, l2, b2;
    sel_bounds(&l1, &b1, &l2, &b2);
    size_t total = 0;
    for (int i = l1; i <= l2; i++) total += (size_t)lines[i].len + 1;
    char *buf = malloc(total + 1);
    if (!buf) return NULL;
    size_t k = 0;
    for (int i = l1; i <= l2; i++) {
        int from = i == l1 ? b1 : 0, to = i == l2 ? b2 : lines[i].len;
        memcpy(buf + k, lines[i].s + from, (size_t)(to - from));
        k += (size_t)(to - from);
        if (i < l2) buf[k++] = '\n';
    }
    buf[k] = 0;
    *out_len = k;
    return buf;
}

static void delete_selection(void) {
    if (!has_selection()) { sel = false; return; }
    int l1, b1, l2, b2;
    sel_bounds(&l1, &b1, &l2, &b2);
    struct line *first = &lines[l1], *last = &lines[l2];
    int tail = last->len - b2;
    if (!reserve(first, b1 + tail)) return;
    memmove(first->s + b1, (l1 == l2 ? first->s : last->s) + b2, (size_t)tail);
    first->len = b1 + tail;
    for (int i = l2; i > l1; i--) delete_line(i);
    cur_line = l1; cur_byte = b1;
    sel = false;
    mark_modified();
}

/* Yapistirma: metni imlecin yerine ekle (satir sonlari yeni satir acar, girinti eklenmez). */
static void insert_string(const char *s, size_t n) {
    size_t start = 0;
    for (size_t i = 0; i <= n; i++) {
        if (i < n && s[i] != '\n') continue;
        size_t len = i - start;
        if (len && s[start + len - 1] == '\r') len--;
        /* sekmeleri bosluga cevir */
        for (size_t j = 0; j < len; j++) {
            if (s[start + j] == '\t') { int col = col_of(&lines[cur_line], cur_byte); insert_text("    ", 4 - col % 4); }
            else {
                size_t run = j;
                while (run < len && s[start + run] != '\t') run++;
                insert_text(s + start + j, (int)(run - j));
                j = run - 1;
            }
        }
        if (i < n) {                                 /* satiri bol */
            struct line *l = &lines[cur_line];
            insert_line(cur_line + 1, l->s + cur_byte, l->len - cur_byte);
            lines[cur_line].len = cur_byte;
            cur_line++; cur_byte = 0;
        }
        start = i + 1;
    }
    mark_modified();
}

static void copy_selection(bool cut) {
    if (!has_selection()) { set_message("Önce metin seçin (Shift + oklar ya da fareyle sürükleyin)"); return; }
    size_t n;
    char *t = selection_text(&n);
    if (!t) return;
    if (gui_clip_set(t, n) == 0) {
        char m[64]; snprintf(m, sizeof m, "%s: %zu bayt", cut ? "Kesildi" : "Kopyalandı", n); set_message(m);
        if (cut) delete_selection();
    } else set_message("Panoya yazılamadı");
    free(t);
}

static void paste(void) {
    size_t n;
    char *t = gui_clip_get(&n);
    if (!t) { set_message("Pano boş"); return; }
    delete_selection();
    insert_string(t, n);
    free(t);
}

static bool is_word(char ch) { return ch == '_' || (unsigned char)ch >= 0x80 || (ch >= '0' && ch <= '9') || ((ch | 32) >= 'a' && (ch | 32) <= 'z'); }

static void select_word(void) {
    struct line *l = &lines[cur_line];
    int a = cur_byte, b = cur_byte;
    while (a > 0 && is_word(l->s[a - 1])) a--;
    while (b < l->len && is_word(l->s[b])) b++;
    if (a == b) return;
    sel = true; sel_line = cur_line; sel_byte = a; cur_byte = b;
}

/* ---- Gorunum ---- */

static int text_rows(void) { return (win->h - BAR_H - STATUS_H - 8) / FONT_H; }
static int text_cols(void) { return (win->w - LEFT - 10) / FONT_W; }

static void keep_cursor_visible(void) {
    int rows = text_rows(), cols = text_cols();
    if (cur_line < top) top = cur_line;
    if (cur_line >= top + rows) top = cur_line - rows + 1;
    int col = col_of(&lines[cur_line], cur_byte);
    if (col < left) left = col;
    if (col >= left + cols) left = col - cols + 1;
    if (top < 0) top = 0;
}

static struct rect save_btn(void) { return rect_make(win->w - 100, 5, 90, BAR_H - 10); }
static bool save_hover;

static void render(void) {
    struct canvas *c = &win->c;
    int w = win->w, h = win->h;
    gfx_unclip(c);
    gfx_fill(c, 0, 0, w, h, RGB(0x1a, 0x1d, 0x23));

    /* ust cubuk: dosya adi ve kaydet dugmesi */
    gfx_fill(c, 0, 0, w, BAR_H, TH_PANEL);
    gfx_text_fit(c, 12, (BAR_H - FONT_H) / 2, path[0] ? path : "Adsız (kaydederken ad sorulur)", w - 130, modified ? TH_TEXT : TH_MUTED);
    gui_button(c, save_btn(), "Kaydet", save_hover, true);

    /* metin */
    int rows = text_rows(), cols = text_cols();
    int y0 = BAR_H + 4;
    gfx_fill(c, 0, y0 - 4, GUTTER + 4, h - y0 - STATUS_H + 4, RGB(0x16, 0x18, 0x1d));
    for (int r = 0; r < rows && top + r < nlines; r++) {
        int ln = top + r, y = y0 + r * FONT_H;
        char num[12];
        snprintf(num, sizeof num, "%5d", ln + 1);
        gfx_text(c, 0, y, num, ln == cur_line ? TH_TEXT : RGB(0x4f, 0x55, 0x62));
        if (ln == cur_line) gfx_fill(c, GUTTER + 4, y, w - GUTTER - 4, FONT_H, RGB(0x21, 0x25, 0x2d));
        struct line *l = &lines[ln];
        if (has_selection()) {                       /* secili kismi boya */
            int l1, b1, l2, b2;
            sel_bounds(&l1, &b1, &l2, &b2);
            if (ln >= l1 && ln <= l2) {
                int c1 = ln == l1 ? col_of(l, b1) : 0, c2 = ln == l2 ? col_of(l, b2) : col_of(l, l->len) + 1;
                c1 -= left; c2 -= left;
                if (c1 < 0) c1 = 0;
                if (c2 > cols) c2 = cols;
                if (c2 > c1) gfx_fill(c, LEFT + c1 * FONT_W, y, (c2 - c1) * FONT_W, FONT_H, TH_SELECT);
            }
        }
        int start = byte_of(l, left), end = byte_of(l, left + cols);
        gfx_text_n(c, LEFT, y, l->s + start, (size_t)(end - start), TH_TEXT);
    }
    /* imlec */
    int ccol = col_of(&lines[cur_line], cur_byte) - left;
    if (mode == MODE_EDIT && cur_line >= top && cur_line < top + rows && ccol >= 0 && ccol <= cols)
        gfx_fill(c, LEFT + ccol * FONT_W - 1, y0 + (cur_line - top) * FONT_H, 2, FONT_H, win->focused ? TH_ACCENT : TH_MUTED);

    /* alt cubuk */
    int sy = h - STATUS_H;
    gfx_fill(c, 0, sy, w, STATUS_H, TH_PANEL);
    if (mode == MODE_SAVE_AS) {
        int x = gfx_text(c, 10, sy + 5, "Dosya adı: ", TH_YELLOW);
        gfx_round(c, x - 4, sy + 2, w - x - 6, STATUS_H - 4, 4, TH_BG);
        int e = gfx_text_fit(c, x, sy + 5, input, w - x - 20, TH_TEXT);
        gfx_fill(c, e + 1, sy + 5, 2, FONT_H, TH_ACCENT);
    } else if (mode == MODE_ASK_QUIT) {
        gfx_text_fit(c, 10, sy + 5, "Değişiklikler kaydedilsin mi?  E: evet   H: hayır   Esc: vazgeç", w - 20, TH_YELLOW);
    } else {
        char info[96];
        snprintf(info, sizeof info, "Satır %d, Sütun %d", cur_line + 1, col_of(&lines[cur_line], cur_byte) + 1);
        int iw = gfx_text_width(info);
        gfx_text(c, w - iw - 12, sy + 5, info, TH_MUTED);
        const char *left_text = uptime_ms() < message_until ? message : "Ctrl+S kaydet · Ctrl+C/X/V kopyala, kes, yapıştır · Ctrl+Q kapat";
        gfx_text_fit(c, 10, sy + 5, left_text, w - iw - 40, uptime_ms() < message_until ? TH_GREEN : TH_MUTED);
    }
    gui_flush(win);
}

/* ---- Girdi ---- */

static void request_quit(void) {
    if (!modified) exit(0);
    mode = MODE_ASK_QUIT;
}

static void start_save(bool then_quit) {
    quit_after_save = then_quit;
    if (path[0]) { if (save() && then_quit) exit(0); mode = MODE_EDIT; return; }
    mode = MODE_SAVE_AS;
    const char *cwd = getenv("PWD");
    snprintf(input, sizeof input, "%s%sadsız.txt", cwd ? cwd : "/", cwd && strcmp(cwd, "/") ? "/" : "");
    input_len = (int)strlen(input);
}

static void prompt_key(uint32_t key) {
    if (mode == MODE_ASK_QUIT) {
        if (key == 'e' || key == 'E' || key == KEY_ENTER) start_save(true);
        else if (key == 'h' || key == 'H') exit(0);
        else if (key == KEY_ESCAPE) mode = MODE_EDIT;
        return;
    }
    if (key == KEY_ESCAPE) { mode = MODE_EDIT; quit_after_save = false; return; }
    if (key == KEY_ENTER) {
        if (!input_len) return;
        path_resolve(input, path, sizeof path);
        mode = MODE_EDIT;
        if (save() && quit_after_save) exit(0);
        return;
    }
    if (key == KEY_BACKSPACE) {
        if (!input_len) return;
        do input_len--; while (input_len && (input[input_len] & 0xC0) == 0x80);
        input[input_len] = 0;
        return;
    }
    if (key < 0x20 || key >= KEY_SPECIAL) return;
    char enc[4];
    int k = (int)utf8_encode(key, enc);
    if (input_len + k >= (int)sizeof input - 1) return;
    memcpy(input + input_len, enc, (size_t)k);
    input_len += k;
    input[input_len] = 0;
}

static void move_vertical(int delta) {
    int col = want_col >= 0 ? want_col : col_of(&lines[cur_line], cur_byte);
    cur_line += delta;
    if (cur_line < 0) cur_line = 0;
    if (cur_line >= nlines) cur_line = nlines - 1;
    cur_byte = byte_of(&lines[cur_line], col);
    want_col = col;
}

static void key(struct gui_event *ev) {
    if (mode != MODE_EDIT) { prompt_key(ev->key); return; }
    if (gui_ctrl(ev, 's')) { start_save(false); return; }
    if (gui_ctrl(ev, 'q')) { request_quit(); return; }
    if (gui_ctrl(ev, 'c')) { copy_selection(false); return; }
    if (gui_ctrl(ev, 'x')) { copy_selection(true); keep_cursor_visible(); return; }
    if (gui_ctrl(ev, 'v')) { paste(); want_col = -1; keep_cursor_visible(); return; }
    if (gui_ctrl(ev, 'a')) {
        sel = true; sel_line = 0; sel_byte = 0;
        cur_line = nlines - 1; cur_byte = lines[cur_line].len;
        keep_cursor_visible();
        return;
    }
    bool ctrl = ev->mods & MOD_CTRL, shift = ev->mods & MOD_SHIFT;
    bool movement = ev->key == KEY_LEFT || ev->key == KEY_RIGHT || ev->key == KEY_UP || ev->key == KEY_DOWN ||
                    ev->key == KEY_PAGE_UP || ev->key == KEY_PAGE_DOWN || ev->key == KEY_HOME || ev->key == KEY_END;
    if (movement) {
        if (shift) start_selection();
        else sel = false;
    } else if (has_selection() && (ev->key == KEY_BACKSPACE || ev->key == KEY_DELETE)) {
        delete_selection();                          /* secili metni sil, baska bir sey yapma */
        want_col = -1;
        keep_cursor_visible();
        return;
    } else if (ev->key == KEY_ENTER || ev->key == KEY_TAB ||
               (ev->key >= 0x20 && ev->key < KEY_SPECIAL && !ctrl)) {
        delete_selection();                          /* yazilan, secimin yerine gecer */
    }
    struct line *l = &lines[cur_line];
    bool vertical = false;
    switch (ev->key) {
    case KEY_LEFT:
        if (cur_byte > 0) { do cur_byte--; while (cur_byte > 0 && (l->s[cur_byte] & 0xC0) == 0x80); }
        else if (cur_line > 0) { cur_line--; cur_byte = lines[cur_line].len; }
        break;
    case KEY_RIGHT:
        if (cur_byte < l->len) { do cur_byte++; while (cur_byte < l->len && (l->s[cur_byte] & 0xC0) == 0x80); }
        else if (cur_line + 1 < nlines) { cur_line++; cur_byte = 0; }
        break;
    case KEY_UP:        move_vertical(-1); vertical = true; break;
    case KEY_DOWN:      move_vertical(1); vertical = true; break;
    case KEY_PAGE_UP:   move_vertical(-text_rows()); vertical = true; break;
    case KEY_PAGE_DOWN: move_vertical(text_rows()); vertical = true; break;
    case KEY_HOME:      if (ctrl) cur_line = 0; cur_byte = 0; break;
    case KEY_END:       if (ctrl) cur_line = nlines - 1; cur_byte = lines[cur_line].len; break;
    case KEY_ENTER:     split_line(); break;
    case KEY_BACKSPACE: backspace(); break;
    case KEY_DELETE:    delete_forward(); break;
    case KEY_TAB: {
        int col = col_of(l, cur_byte);
        insert_text("    ", 4 - col % 4);
        break;
    }
    default:
        if (ev->key >= 0x20 && ev->key < KEY_SPECIAL && !ctrl) {
            char enc[4];
            insert_text(enc, (int)utf8_encode(ev->key, enc));
        }
    }
    if (!vertical) want_col = -1;
    keep_cursor_visible();
}

static void mouse(struct gui_event *ev) {
    bool h = rect_has(save_btn(), ev->x, ev->y) && ev->kind != GUI_MOUSE_LEAVE;
    save_hover = h;
    if (ev->kind == GUI_MOUSE_WHEEL) {
        top -= ev->wheel * 3;
        if (top > nlines - 1) top = nlines - 1;
        if (top < 0) top = 0;
        return;
    }
    int y0 = BAR_H + 4;
    if (ev->kind == GUI_MOUSE_UP) { dragging = false; return; }
    if (ev->kind == GUI_MOUSE_MOVE && dragging && (ev->buttons & MOUSE_LEFT)) {
        /* surukleme: imleci tasi (capa yerinde kalir); kenarlarda kaydir */
        int r = ev->y < y0 ? -1 : (ev->y - y0) / FONT_H;
        if (r < 0 && top > 0) top--;
        if (r >= text_rows() && top + text_rows() < nlines) top++;
        int ln = top + (r < 0 ? 0 : r);
        if (ln >= nlines) ln = nlines - 1;
        int col = left + (ev->x - LEFT + FONT_W / 2) / FONT_W;
        cur_line = ln;
        cur_byte = byte_of(&lines[ln], col < 0 ? 0 : col);
        return;
    }
    if (ev->kind != GUI_MOUSE_DOWN || !(ev->buttons & MOUSE_LEFT)) return;
    if (h) { start_save(false); return; }
    if (mode != MODE_EDIT || ev->y < y0 || ev->y >= win->h - STATUS_H) return;
    int ln = top + (ev->y - y0) / FONT_H;
    if (ln >= nlines) ln = nlines - 1;
    int col = left + (ev->x - LEFT + FONT_W / 2) / FONT_W;
    if (col < 0) col = 0;
    cur_line = ln;
    cur_byte = byte_of(&lines[ln], col);
    want_col = -1;
    sel = true; sel_line = cur_line; sel_byte = cur_byte;   /* surukleme buradan baslar */
    dragging = true;
    if (ev->clicks >= 2) { select_word(); dragging = false; }
}

int main(int argc, char **argv) {
    if (gui_init() < 0) { printf("editor: pencere sunucusu yok\n"); return 1; }
    win = gui_open("Not Defteri", 720, 480, GUI_RESIZABLE);
    if (!win) return 1;
    if (argc > 1) { path_resolve(argv[1], path, sizeof path); load(path); }
    if (!nlines) insert_line(0, "", 0);
    want_col = -1;
    update_title();
    render();
    gui_timer(1000, 1000);                      /* durum mesaji zamaninda silinsin */
    for (;;) {
        struct gui_event ev;
        if (gui_wait(&ev) < 0) continue;
        bool redraw = true;
        switch (ev.type) {
        case GUI_EV_CLOSE:  request_quit(); break;
        case GUI_EV_KEY:    if (ev.pressed) key(&ev); else redraw = false; break;
        case GUI_EV_MOUSE: {
            bool before = save_hover;
            mouse(&ev);
            redraw = ev.kind != GUI_MOUSE_MOVE || before != save_hover || dragging;
            break;
        }
        case GUI_EV_RESIZE: gui_resize(win, ev.w, ev.h); keep_cursor_visible(); break;
        case GUI_EV_TIMER:  redraw = message_until && uptime_ms() >= message_until; if (redraw) message_until = 0; break;
        case GUI_EV_FOCUS:  break;
        default: redraw = false;
        }
        if (redraw) render();
    }
}

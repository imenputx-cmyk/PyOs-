/* dosyalar - Dosya yoneticisi.
 *
 * Fare: tek tik secer, cift tik acar (klasore girer, metni Not Defteri'nde,
 * /bin icindeki programi terminalde calistirir). Tekerlek kaydirir.
 * Klavye: oklar sec, Enter ac, Geri (Backspace) ust klasor, Delete sil,
 * F2 yeniden adlandir, Ctrl+N yeni klasor, F5 yenile. */
#include <gui.h>
#include <pyos/time.h>

#define TOOL_H   44
#define HEAD_H   26
#define ROW_H    26
#define STATUS_H 28

struct entry { char name[FS_NAME_MAX]; bool dir; uint64_t size; int64_t mtime; };

static struct gui_window *win;
static char cwd[FS_PATH_MAX] = "/";
static struct entry *entries;
static int nentries, cap_entries;
static int selected = -1, top;           /* secili satir ve en ustte gorunen satir */
static int hover_btn = -1;
static char status[160];
static uint64_t free_bytes;

/* Alt cubuktaki soru / ad girisi */
enum { MODE_NORMAL, MODE_NEWDIR, MODE_RENAME, MODE_DELETE };
static int  mode;
static char input[FS_NAME_MAX];
static size_t input_len;

/* Arac cubugu dugmeleri */
enum { BTN_UP, BTN_NEWDIR, BTN_RENAME, BTN_DELETE, BTN_COUNT };
static const char *btn_labels[BTN_COUNT] = { "↑ Üst", "Yeni klasör", "Ad değiştir", "Sil" };
static struct rect btn_rect(int i) {
    static const int widths[BTN_COUNT] = { 64, 104, 104, 52 };
    int x = 10;
    for (int k = 0; k < i; k++) x += widths[k] + 6;
    return rect_make(x, 8, widths[i], TOOL_H - 16);
}

static int list_y(void) { return TOOL_H + HEAD_H; }
static int list_h(void) { return win->h - TOOL_H - HEAD_H - STATUS_H; }
static int visible_rows(void) { return list_h() / ROW_H; }

static int cmp_entry(const struct entry *a, const struct entry *b) {
    if (a->dir != b->dir) return a->dir ? -1 : 1;
    /* buyuk/kucuk harf ayirmadan (ASCII) */
    const unsigned char *x = (const unsigned char *)a->name, *y = (const unsigned char *)b->name;
    for (;; x++, y++) {
        int cx = *x >= 'A' && *x <= 'Z' ? *x + 32 : *x;
        int cy = *y >= 'A' && *y <= 'Z' ? *y + 32 : *y;
        if (cx != cy || !cx) return cx - cy;
    }
}

static void sort_entries(void) {          /* eklemeli siralama: liste kucuk */
    for (int i = 1; i < nentries; i++) {
        struct entry e = entries[i];
        int j = i - 1;
        while (j >= 0 && cmp_entry(&entries[j], &e) > 0) { entries[j + 1] = entries[j]; j--; }
        entries[j + 1] = e;
    }
}

static void load(void) {
    nentries = 0;
    DIR *d = opendir(cwd);
    if (!d) { snprintf(status, sizeof status, "Açılamadı: %s", strerror(errno)); return; }
    struct dirent *e;
    while ((e = readdir(d))) {
        if (nentries == cap_entries) {
            int nc = cap_entries ? cap_entries * 2 : 64;
            struct entry *n = realloc(entries, (size_t)nc * sizeof *n);
            if (!n) break;
            entries = n; cap_entries = nc;
        }
        struct entry *x = &entries[nentries++];
        strncpy_safe(x->name, e->d_name, sizeof x->name);
        x->dir = e->d_type == DT_DIR;
        x->size = e->d_size;
        x->mtime = e->d_mtime;
    }
    closedir(d);
    sort_entries();
    struct fs_usage u;
    free_bytes = fs_usage(&u) == 0 ? u.free : 0;
    snprintf(status, sizeof status, "%d öğe · %lu MiB boş", nentries, (unsigned long)(free_bytes >> 20));
    if (selected >= nentries) selected = nentries - 1;
    if (top > selected && selected >= 0) top = selected;
    if (top < 0) top = 0;
}

static void join(char *out, size_t size, const char *name) {
    if (strcmp(cwd, "/") == 0) snprintf(out, size, "/%s", name);
    else snprintf(out, size, "%s/%s", cwd, name);
}

static void title_update(void) {
    char t[96];
    const char *base = strrchr(cwd, '/');
    snprintf(t, sizeof t, "Dosyalar — %s", (base && base[1]) ? base + 1 : "/");
    gui_title(win, t);
}

static void change_dir(const char *path) {
    char abs[FS_PATH_MAX];
    if (path_resolve(path, abs, sizeof abs) < 0) return;
    struct stat st;
    if (stat(abs, &st) < 0 || !S_ISDIR(st.st_mode)) { snprintf(status, sizeof status, "%s: %s", path, strerror(errno)); return; }
    char old[FS_PATH_MAX];
    strncpy_safe(old, cwd, sizeof old);
    strncpy_safe(cwd, abs, sizeof cwd);
    chdir(cwd);
    selected = 0; top = 0;
    load();
    /* Ust klasore cikinca geldigimiz klasoru sec */
    size_t n = strlen(abs);
    const char *rest = NULL;
    if (n == 1 && old[1]) rest = old + 1;
    else if (strncmp(old, abs, n) == 0 && old[n] == '/') rest = old + n + 1;
    if (rest) {
        char name[FS_NAME_MAX];
        strncpy_safe(name, rest, sizeof name);
        char *slash = strchr(name, '/');
        if (slash) *slash = 0;
        for (int i = 0; i < nentries; i++) if (strcmp(entries[i].name, name) == 0) selected = i;
    }
    if (selected >= nentries) selected = nentries - 1;
    int vis = visible_rows();
    if (selected >= top + vis) top = selected - vis + 1;
    title_update();
}

static void go_up(void) {
    if (strcmp(cwd, "/") == 0) return;
    change_dir("..");
}

static bool ends_with(const char *s, const char *suffix) {
    size_t a = strlen(s), b = strlen(suffix);
    return a >= b && strcmp(s + a - b, suffix) == 0;
}

static void open_entry(int i) {
    if (i < 0 || i >= nentries) return;
    struct entry *e = &entries[i];
    char path[FS_PATH_MAX];
    join(path, sizeof path, e->name);
    if (e->dir) { change_dir(path); return; }
    char pwd[FS_PATH_MAX + 8];
    snprintf(pwd, sizeof pwd, "PWD=%s", cwd);
    char *extra[] = { pwd, NULL };
    long pid;
    if (strcmp(cwd, "/bin") == 0) {
        /* Grafik programlar dogrudan, digerleri terminalde calisir */
        static const char *gui_apps[] = { "terminal", "dosyalar", "editor", "yilan", NULL };
        bool is_gui = false;
        for (int k = 0; gui_apps[k]; k++) if (strcmp(e->name, gui_apps[k]) == 0) is_gui = true;
        if (is_gui) { char *argv[] = { e->name, NULL }; pid = spawn_program(path, argv, extra); }
        else { char *argv[] = { "terminal", path, NULL }; pid = spawn_program("/bin/terminal", argv, extra); }
    } else if (ends_with(e->name, ".bin") || ends_with(e->name, ".img")) {
        snprintf(status, sizeof status, "%s: bu tür dosya açılamıyor", e->name);
        return;
    } else {
        char *argv[] = { "editor", path, NULL };
        pid = spawn_program("/bin/editor", argv, extra);
    }
    if (pid < 0) snprintf(status, sizeof status, "Başlatılamadı: %s", strerror((int)-pid));
    else snprintf(status, sizeof status, "Açılıyor: %s", e->name);
}

/* ---- Cizim ---- */

static void draw_icon(struct canvas *c, int x, int y, bool dir) {
    if (dir) {
        gfx_round(c, x, y + 2, 8, 4, 2, RGB(0xd9, 0xa4, 0x30));
        gfx_round(c, x, y + 4, 18, 12, 2, TH_YELLOW);
    } else {
        gfx_fill(c, x + 3, y, 12, 16, RGB(0xdd, 0xe1, 0xe8));
        gfx_fill(c, x + 5, y + 4, 8, 1, TH_MUTED);
        gfx_fill(c, x + 5, y + 7, 8, 1, TH_MUTED);
        gfx_fill(c, x + 5, y + 10, 6, 1, TH_MUTED);
    }
}

static void format_size(char *out, size_t n, uint64_t s) {
    if (s < 1024) snprintf(out, n, "%lu B", (unsigned long)s);
    else if (s < 1024 * 1024) snprintf(out, n, "%lu.%lu KiB", (unsigned long)(s / 1024), (unsigned long)(s % 1024 * 10 / 1024));
    else snprintf(out, n, "%lu.%lu MiB", (unsigned long)(s >> 20), (unsigned long)((s % (1 << 20)) * 10 >> 20));
}

static void render(void) {
    struct canvas *c = &win->c;
    int w = win->w;
    gfx_unclip(c);
    gfx_fill(c, 0, 0, w, win->h, TH_BG);

    /* arac cubugu */
    gfx_fill(c, 0, 0, w, TOOL_H, TH_PANEL);
    for (int i = 0; i < BTN_COUNT; i++)
        gui_button(c, btn_rect(i), btn_labels[i], hover_btn == i, false);
    struct rect last = btn_rect(BTN_COUNT - 1);
    int px = last.x + last.w + 14;
    gfx_round(c, px, 8, w - px - 10, TOOL_H - 16, 6, TH_BG);
    gfx_text_fit(c, px + 10, (TOOL_H - FONT_H) / 2, cwd, w - px - 30, TH_TEXT);

    /* sutun basliklari */
    int name_x = 40, size_x = w - 230, date_x = w - 140;
    gfx_fill(c, 0, TOOL_H, w, HEAD_H, TH_BG);
    gfx_text(c, name_x, TOOL_H + 5, "Ad", TH_MUTED);
    gfx_text(c, size_x, TOOL_H + 5, "Boyut", TH_MUTED);
    gfx_text(c, date_x, TOOL_H + 5, "Değişme", TH_MUTED);
    gfx_fill(c, 10, TOOL_H + HEAD_H - 1, w - 20, 1, TH_BORDER);

    /* liste */
    gfx_clip(c, rect_make(0, list_y(), w, list_h()));
    int vis = visible_rows() + 1;
    for (int k = 0; k < vis && top + k < nentries; k++) {
        int i = top + k, y = list_y() + k * ROW_H;
        struct entry *e = &entries[i];
        if (i == selected) gfx_round(c, 6, y + 1, w - 12, ROW_H - 2, 5, win->focused ? TH_SELECT : TH_PANEL);
        draw_icon(c, 14, y + 5, e->dir);
        gfx_text_fit(c, name_x, y + 5, e->name, size_x - name_x - 12, TH_TEXT);
        if (!e->dir) {
            char sz[24];
            format_size(sz, sizeof sz, e->size);
            gfx_text(c, size_x, y + 5, sz, TH_MUTED);
        }
        struct civil_time t;
        unix_to_civil(e->mtime + TIMEZONE_OFFSET, &t);
        char date[24];
        snprintf(date, sizeof date, "%02d.%02d.%d %02d:%02d", t.day, t.month, t.year % 100, t.hour, t.minute);
        gfx_text(c, date_x, y + 5, date, TH_MUTED);
    }
    if (!nentries) gfx_text(c, name_x, list_y() + 10, "(boş klasör)", TH_MUTED);
    /* kaydirma cubugu */
    if (nentries > visible_rows()) {
        int lh = list_h(), th = lh * visible_rows() / nentries;
        if (th < 20) th = 20;
        int ty = list_y() + (lh - th) * top / (nentries - visible_rows());
        gfx_round(c, w - 7, ty, 4, th, 2, TH_BORDER);
    }
    gfx_unclip(c);

    /* alt cubuk: durum ya da soru */
    int sy = win->h - STATUS_H;
    gfx_fill(c, 0, sy, w, STATUS_H, TH_PANEL);
    if (mode == MODE_NORMAL) {
        gfx_text_fit(c, 12, sy + 6, status, w - 24, TH_MUTED);
    } else if (mode == MODE_DELETE) {
        char q[FS_NAME_MAX + 64];
        snprintf(q, sizeof q, "\"%s\" silinsin mi?  Enter: evet, Esc: hayır", entries[selected].name);
        gfx_text_fit(c, 12, sy + 6, q, w - 24, TH_YELLOW);
    } else {
        const char *label = mode == MODE_NEWDIR ? "Yeni klasör adı: " : "Yeni ad: ";
        int x = gfx_text(c, 12, sy + 6, label, TH_YELLOW);
        gfx_round(c, x - 4, sy + 3, w - x - 8, STATUS_H - 6, 4, TH_BG);
        int end = gfx_text(c, x, sy + 6, input, TH_TEXT);
        gfx_fill(c, end + 1, sy + 6, 2, FONT_H, TH_ACCENT);
    }
    gui_flush(win);
}

static void ensure_visible(void) {
    int vis = visible_rows();
    if (selected < top) top = selected;
    if (selected >= top + vis) top = selected - vis + 1;
    if (top < 0) top = 0;
}

static void begin_input(int m, const char *initial) {
    mode = m;
    strncpy_safe(input, initial, sizeof input);
    input_len = strlen(input);
}

static void finish_input(void) {
    char path[FS_PATH_MAX];
    if (mode == MODE_DELETE) {
        join(path, sizeof path, entries[selected].name);
        int r = entries[selected].dir ? rmdir(path) : unlink(path);
        if (r < 0) snprintf(status, sizeof status, "Silinemedi: %s", strerror(errno));
        mode = MODE_NORMAL;
        load();
        if (r == 0) snprintf(status, sizeof status, "Silindi");
        return;
    }
    if (!input_len) { mode = MODE_NORMAL; return; }
    join(path, sizeof path, input);
    int r;
    if (mode == MODE_NEWDIR) r = mkdir(path, 0);
    else {
        char old[FS_PATH_MAX];
        join(old, sizeof old, entries[selected].name);
        r = rename(old, path);
    }
    int saved = errno;
    mode = MODE_NORMAL;
    load();
    if (r < 0) snprintf(status, sizeof status, "Olmadı: %s", strerror(saved));
    else for (int i = 0; i < nentries; i++) if (strcmp(entries[i].name, input) == 0) { selected = i; ensure_visible(); }
}

static void input_key(uint32_t key) {
    if (key == KEY_ESCAPE) { mode = MODE_NORMAL; return; }
    if (key == KEY_ENTER) { finish_input(); return; }
    if (mode == MODE_DELETE) return;
    if (key == KEY_BACKSPACE) {
        if (!input_len) return;
        do input_len--; while (input_len && (input[input_len] & 0xC0) == 0x80);
        input[input_len] = 0;
        return;
    }
    if (key < 0x20 || key >= KEY_SPECIAL || key == '/') return;
    char enc[4];
    size_t k = utf8_encode(key, enc);
    if (input_len + k >= sizeof input - 1) return;
    memcpy(input + input_len, enc, k);
    input_len += k;
    input[input_len] = 0;
}

static void do_button(int b) {
    switch (b) {
    case BTN_UP:     go_up(); break;
    case BTN_NEWDIR: begin_input(MODE_NEWDIR, "yeni klasör"); break;
    case BTN_RENAME: if (selected >= 0) begin_input(MODE_RENAME, entries[selected].name); break;
    case BTN_DELETE: if (selected >= 0) mode = MODE_DELETE; break;
    }
}

static void key(struct gui_event *ev) {
    if (mode != MODE_NORMAL) { input_key(ev->key); return; }
    if (gui_ctrl(ev, 'n')) { do_button(BTN_NEWDIR); return; }
    if (gui_ctrl(ev, 'q')) exit(0);
    int vis = visible_rows();
    switch (ev->key) {
    case KEY_UP:        if (selected > 0) selected--; break;
    case KEY_DOWN:      if (selected < nentries - 1) selected++; break;
    case KEY_PAGE_UP:   selected -= vis; if (selected < 0) selected = 0; break;
    case KEY_PAGE_DOWN: selected += vis; if (selected >= nentries) selected = nentries - 1; break;
    case KEY_HOME:      selected = 0; break;
    case KEY_END:       selected = nentries - 1; break;
    case KEY_ENTER:     open_entry(selected); return;
    case KEY_BACKSPACE: go_up(); return;
    case KEY_DELETE:    do_button(BTN_DELETE); return;
    case KEY_F2:        do_button(BTN_RENAME); return;
    case KEY_F5:        load(); return;
    }
    if (selected < 0 && nentries) selected = 0;
    ensure_visible();
}

static void mouse(struct gui_event *ev) {
    int old_hover = hover_btn;
    hover_btn = -1;
    for (int i = 0; i < BTN_COUNT; i++) if (rect_has(btn_rect(i), ev->x, ev->y)) hover_btn = i;
    if (ev->kind == GUI_MOUSE_LEAVE) hover_btn = -1;
    if (ev->kind == GUI_MOUSE_WHEEL) {
        top -= ev->wheel * 3;
        int max = nentries - visible_rows();
        if (top > max) top = max;
        if (top < 0) top = 0;
        return;
    }
    if (ev->kind != GUI_MOUSE_DOWN || !(ev->buttons & MOUSE_LEFT)) { (void)old_hover; return; }
    if (hover_btn >= 0) { do_button(hover_btn); return; }
    if (ev->y >= list_y() && ev->y < list_y() + list_h()) {
        if (mode != MODE_NORMAL) mode = MODE_NORMAL;
        int i = top + (ev->y - list_y()) / ROW_H;
        if (i >= nentries) { selected = -1; return; }
        if (ev->clicks >= 2 && i == selected) open_entry(i);
        else selected = i;
    }
}

int main(int argc, char **argv) {
    if (gui_init() < 0) { printf("dosyalar: pencere sunucusu yok\n"); return 1; }
    if (argc > 1) strncpy_safe(cwd, argv[1], sizeof cwd);
    else { const char *p = getenv("PWD"); if (p) strncpy_safe(cwd, p, sizeof cwd); }
    win = gui_open("Dosyalar", 660, 460, GUI_RESIZABLE);
    if (!win) return 1;
    change_dir(cwd);
    render();
    for (;;) {
        struct gui_event ev;
        if (gui_wait(&ev) < 0) continue;
        bool redraw = true;
        switch (ev.type) {
        case GUI_EV_CLOSE: exit(0);
        case GUI_EV_KEY:   if (ev.pressed) key(&ev); else redraw = false; break;
        case GUI_EV_MOUSE: {
            int h = hover_btn;
            mouse(&ev);
            redraw = ev.kind != GUI_MOUSE_MOVE || h != hover_btn;
            break;
        }
        case GUI_EV_RESIZE: gui_resize(win, ev.w, ev.h); ensure_visible(); break;
        case GUI_EV_FOCUS:  break;
        default: redraw = false;
        }
        if (redraw) render();
    }
}

/* ekran - Ekran ayarlari: cozunurlugu degistir.
 *
 * Listeden bir cozunurluk secilip "Uygula"ya basilinca pencere sunucusu ekran
 * kartini yeni moda alir. Secim diske (/ekran.txt) kaydedilir; masaustu bir
 * sonraki acilista da ayni cozunurlukle baslar. Ekran karti degistirmeyi
 * desteklemiyorsa (sadece QEMU/Bochs/VirtualBox'in "std" karti destekler)
 * bunu soyler. */
#include <gui.h>

#define WIN_W   360
#define ROW_H   34
#define TOP     64

static const struct { int w, h; } modes[] = {
    {  800,  600 }, { 1024,  768 }, { 1280,  720 }, { 1280,  800 },
    { 1366,  768 }, { 1440,  900 }, { 1600,  900 }, { 1920, 1080 },
};
#define NMODES ((int)(sizeof modes / sizeof modes[0]))

static struct gui_window *win;
static int  cur_w, cur_h;          /* su anki ekran */
static int  selected = -1, hover = -1;
static bool hover_apply, supported;
static char status[96];
static uint32_t status_color = TH_MUTED;

static int win_h(void) { return TOP + NMODES * ROW_H + 96; }
static struct rect row_rect(int i) { return rect_make(16, TOP + i * ROW_H, WIN_W - 32, ROW_H - 4); }
static struct rect apply_rect(void) { return rect_make(WIN_W - 16 - 110, TOP + NMODES * ROW_H + 14, 110, 32); }

static void read_screen(void) {
    int w, h;
    gui_screen(&w, &h);
    cur_w = w; cur_h = h + GUI_TASKBAR_H;
}

static void render(void) {
    struct canvas *c = &win->c;
    gfx_fill(c, 0, 0, win->w, win->h, TH_BG);
    gfx_text(c, 16, 14, "Ekran çözünürlüğü", TH_TEXT);
    char buf[64];
    snprintf(buf, sizeof buf, "Şu an: %d x %d", cur_w, cur_h);
    gfx_text(c, 16, 36, buf, TH_MUTED);

    for (int i = 0; i < NMODES; i++) {
        struct rect r = row_rect(i);
        bool now = modes[i].w == cur_w && modes[i].h == cur_h;
        uint32_t bg = i == selected ? TH_SELECT : i == hover ? TH_HOVER : TH_PANEL;
        gfx_round(c, r.x, r.y, r.w, r.h, 6, bg);
        /* secim dairesi */
        int cx = r.x + 18, cy = r.y + r.h / 2;
        gfx_disc(c, cx, cy, 7, TH_BORDER);
        gfx_disc(c, cx, cy, 5, bg);
        if (i == selected) gfx_disc(c, cx, cy, 4, TH_ACCENT);
        snprintf(buf, sizeof buf, "%d x %d", modes[i].w, modes[i].h);
        gfx_text(c, r.x + 38, r.y + (r.h - FONT_H) / 2, buf, TH_TEXT);
        if (now) gfx_text(c, r.x + r.w - gfx_text_width("(şu an)") - 12, r.y + (r.h - FONT_H) / 2, "(şu an)", TH_GREEN);
    }

    struct rect a = apply_rect();
    if (supported) gui_button(c, a, "Uygula", hover_apply, true);
    gfx_text(c, 16, a.y + a.h + 14, status, status_color);
    gui_flush(win);
}

static void set_status(const char *s, uint32_t color) {
    strncpy_safe(status, s, sizeof status);
    status_color = color;
}

static void apply(void) {
    if (selected < 0) { set_status("Önce bir çözünürlük seçin.", TH_YELLOW); return; }
    int w = modes[selected].w, h = modes[selected].h;
    if (w == cur_w && h == cur_h) { set_status("Zaten bu çözünürlükte.", TH_MUTED); return; }
    int r = gui_set_mode(w, h);
    if (r < 0) {
        char buf[96];
        snprintf(buf, sizeof buf, "Olmadı: %s", r == -E_INVAL ? "ekran kartı bu modu desteklemiyor" : strerror(-r));
        set_status(buf, TH_RED);
        return;
    }
    read_screen();
    set_status("Uygulandı ve kaydedildi.", TH_GREEN);
}

int main(void) {
    if (gui_init() < 0) { printf("ekran: masaüstü çalışmıyor\n"); return 1; }
    win = gui_open("Ekran Ayarları", WIN_W, win_h(), 0);
    if (!win) { printf("ekran: pencere açılamadı\n"); return 1; }
    read_screen();
    supported = gui_set_mode(0, 0) == 0;
    if (!supported) set_status("Bu ekran kartında çözünürlük değişmiyor.", TH_YELLOW);
    for (int i = 0; i < NMODES; i++) if (modes[i].w == cur_w && modes[i].h == cur_h) selected = i;
    render();

    struct gui_event ev;
    while (gui_wait(&ev) == 0) {
        if (ev.type == GUI_EV_CLOSE) break;
        if (ev.type == GUI_EV_MOUSE) {
            int oh = hover; bool oa = hover_apply;
            hover = -1;
            for (int i = 0; i < NMODES; i++) if (rect_has(row_rect(i), ev.x, ev.y)) hover = i;
            hover_apply = supported && rect_has(apply_rect(), ev.x, ev.y);
            if (ev.kind == GUI_MOUSE_LEAVE) { hover = -1; hover_apply = false; }
            if (ev.kind == GUI_MOUSE_DOWN && ev.buttons & MOUSE_LEFT) {
                if (hover >= 0) { selected = hover; if (ev.clicks >= 2 && supported) apply(); }
                else if (hover_apply) apply();
                render();
            } else if (hover != oh || hover_apply != oa) render();
        } else if (ev.type == GUI_EV_KEY && ev.pressed) {
            if (ev.key == KEY_UP && selected > 0) selected--;
            else if (ev.key == KEY_DOWN && selected < NMODES - 1) selected++;
            else if (ev.key == KEY_UP && selected < 0) selected = 0;
            else if (ev.key == KEY_DOWN && selected < 0) selected = 0;
            else if (ev.key == KEY_ENTER && supported) apply();
            else if (ev.key == KEY_ESCAPE) break;
            else continue;
            render();
        }
    }
    gui_close(win);
    return 0;
}

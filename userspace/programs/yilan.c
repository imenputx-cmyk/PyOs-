/* yilan - Yilan oyunu.
 *
 * Oklarla (ya da W A S D) yilani yonlendir, kirmizi elmalari ye. Her elma
 * yilani uzatir ve biraz hizlandirir. Duvara ya da kendine carpinca oyun biter.
 * Bosluk: basla / yeniden basla, P: duraklat. En yuksek puan diske kaydedilir.
 *
 * Oyun "tik"lerle ilerler: pencere sunucusunun zamanlayicisi her tikte bir
 * olay gonderir, yilan bir kare ilerler. */
#include <gui.h>

#define CELL   20
#define GW     28                 /* izgara genisligi (kare) */
#define GH     20
#define TOP    44                 /* puan cubugu */
#define MAXLEN (GW * GH)
#define RECORD_FILE "/yilan-rekor.txt"

enum { READY, PLAYING, PAUSED, OVER };

static struct gui_window *win;
static int  state = READY;
static int  sx[MAXLEN], sy[MAXLEN], len;          /* sx[0], sy[0]: bas */
static int  dir_x = 1, dir_y;
static int  queue_x[3], queue_y[3], nqueue;       /* sonraki tiklerde uygulanacak donusler */
static int  food_x, food_y;
static int  score, best, speed_ms;
static bool new_record;
static uint64_t rng;

static uint32_t rand32(void) {
    rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;   /* xorshift */
    return (uint32_t)rng;
}

static void load_record(void) {
    char buf[32] = { 0 };
    int fd = open(RECORD_FILE, O_RDONLY);
    if (fd < 0) return;
    read(fd, buf, sizeof buf - 1);
    close(fd);
    best = 0;
    for (char *p = buf; *p >= '0' && *p <= '9'; p++) best = best * 10 + (*p - '0');
}

static void save_record(void) {
    int fd = open(RECORD_FILE, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return;
    char buf[32];
    int n = snprintf(buf, sizeof buf, "%d\n", best);
    write(fd, buf, (size_t)n);
    close(fd);
}

static bool on_snake(int x, int y, int skip_tail) {
    for (int i = 0; i < len - skip_tail; i++) if (sx[i] == x && sy[i] == y) return true;
    return false;
}

static void place_food(void) {
    if (len >= MAXLEN) return;
    do { food_x = (int)(rand32() % GW); food_y = (int)(rand32() % GH); } while (on_snake(food_x, food_y, 0));
}

static void set_speed(int ms) {
    speed_ms = ms;
    gui_timer(ms, ms);
}

static void reset(void) {
    len = 4;
    for (int i = 0; i < len; i++) { sx[i] = GW / 2 - i; sy[i] = GH / 2; }
    dir_x = 1; dir_y = 0; nqueue = 0;
    score = 0; new_record = false;
    place_food();
    set_speed(140);
}

/* ---- Cizim ---- */

static void draw_cell(struct canvas *c, int x, int y, uint32_t color, int inset) {
    gfx_round(c, x * CELL + inset, TOP + y * CELL + inset, CELL - 2 * inset, CELL - 2 * inset, 5, color);
}

static void center_text(struct canvas *c, int y, const char *s, uint32_t color, int scale) {
    int w = gfx_text_width(s) * scale;
    if (scale == 1) gfx_text(c, (win->w - w) / 2, y, s, color);
    else gfx_text_big(c, (win->w - w) / 2, y, s, color, scale);
}

static void render(void) {
    struct canvas *c = &win->c;
    /* puan cubugu */
    gfx_fill(c, 0, 0, win->w, TOP, TH_PANEL);
    char buf[64];
    snprintf(buf, sizeof buf, "Puan: %d", score);
    gfx_text(c, 14, (TOP - FONT_H) / 2, buf, TH_TEXT);
    snprintf(buf, sizeof buf, "Rekor: %d", best);
    gfx_text(c, win->w - gfx_text_width(buf) - 14, (TOP - FONT_H) / 2, buf, TH_YELLOW);
    snprintf(buf, sizeof buf, "Uzunluk %d", len);
    center_text(c, (TOP - FONT_H) / 2, buf, TH_MUTED, 1);

    /* oyun alani: dama desenli zemin */
    for (int y = 0; y < GH; y++)
        for (int x = 0; x < GW; x++)
            gfx_fill(c, x * CELL, TOP + y * CELL, CELL, CELL, (x + y) & 1 ? RGB(0x17, 0x23, 0x1d) : RGB(0x1a, 0x28, 0x21));

    /* elma */
    int fx = food_x * CELL + CELL / 2, fy = TOP + food_y * CELL + CELL / 2;
    gfx_disc(c, fx, fy + 1, CELL / 2 - 3, TH_RED);
    gfx_disc(c, fx - 2, fy - 2, 2, RGB(0xff, 0xb0, 0xb0));
    gfx_fill(c, fx, fy - CELL / 2 + 2, 2, 4, RGB(0x8a, 0x5a, 0x2a));
    gfx_round(c, fx + 2, fy - CELL / 2 + 2, 5, 3, 1, TH_GREEN);

    /* yilan: bastan kuyruga renk acilir */
    for (int i = len - 1; i >= 0; i--) {
        int t = len > 1 ? i * 120 / (len - 1) : 0;
        uint32_t col = gfx_mix(RGB(0x5c, 0xd6, 0x95), RGB(0x2a, 0x7a, 0x55), t);
        draw_cell(c, sx[i], sy[i], col, i == 0 ? 1 : 2);
    }
    /* gozler */
    int hx = sx[0] * CELL + CELL / 2, hy = TOP + sy[0] * CELL + CELL / 2;
    int ex = dir_y ? 4 : 0, ey = dir_x ? 4 : 0;
    gfx_disc(c, hx + dir_x * 4 - ex, hy + dir_y * 4 - ey, 2, RGB(0x10, 0x10, 0x10));
    gfx_disc(c, hx + dir_x * 4 + ex, hy + dir_y * 4 + ey, 2, RGB(0x10, 0x10, 0x10));

    /* durum yazilari */
    int mid = TOP + GH * CELL / 2;
    if (state != PLAYING) gfx_shade(c, 0, TOP, win->w, GH * CELL, 0, 110);
    if (state == READY) {
        center_text(c, mid - 60, "YILAN", TH_GREEN, 4);
        center_text(c, mid + 16, "Başlamak için Boşluk tuşuna basın", TH_TEXT, 1);
        center_text(c, mid + 40, "Oklar ya da W A S D: yön   ·   P: duraklat", TH_MUTED, 1);
    } else if (state == PAUSED) {
        center_text(c, mid - 24, "DURAKLATILDI", TH_YELLOW, 3);
        center_text(c, mid + 34, "Devam etmek için P ya da Boşluk", TH_TEXT, 1);
    } else if (state == OVER) {
        center_text(c, mid - 56, "OYUN BİTTİ", TH_RED, 3);
        snprintf(buf, sizeof buf, "Puan: %d", score);
        center_text(c, mid + 4, buf, TH_TEXT, 2);
        if (new_record) center_text(c, mid + 44, "Yeni rekor!", TH_YELLOW, 1);
        center_text(c, mid + 70, "Tekrar oynamak için Boşluk", TH_MUTED, 1);
    }
    gui_flush(win);
}

/* ---- Oyun ---- */

static void tick(void) {
    if (nqueue) {
        dir_x = queue_x[0]; dir_y = queue_y[0];
        for (int i = 1; i < nqueue; i++) { queue_x[i - 1] = queue_x[i]; queue_y[i - 1] = queue_y[i]; }
        nqueue--;
    }
    int nx = sx[0] + dir_x, ny = sy[0] + dir_y;
    bool eat = nx == food_x && ny == food_y;
    if (nx < 0 || ny < 0 || nx >= GW || ny >= GH || on_snake(nx, ny, eat ? 0 : 1)) {
        state = OVER;
        gui_timer(0, 0);
        if (score > best) { best = score; new_record = true; save_record(); }
        return;
    }
    if (eat && len < MAXLEN) len++;
    for (int i = len - 1; i > 0; i--) { sx[i] = sx[i - 1]; sy[i] = sy[i - 1]; }
    sx[0] = nx; sy[0] = ny;
    if (eat) {
        score += 10;
        place_food();
        if (speed_ms > 60) set_speed(speed_ms - 5);
    }
}

static void turn(int x, int y) {
    int lx = nqueue ? queue_x[nqueue - 1] : dir_x, ly = nqueue ? queue_y[nqueue - 1] : dir_y;
    if ((x == -lx && y == -ly) || (x == lx && y == ly) || nqueue == 3) return;   /* geri donus yok */
    queue_x[nqueue] = x; queue_y[nqueue] = y; nqueue++;
}

static void key(uint32_t k) {
    if (k == ' ' || k == KEY_ENTER) {
        if (state == READY || state == OVER) { reset(); state = PLAYING; }
        else if (state == PAUSED) { state = PLAYING; set_speed(speed_ms); }
        return;
    }
    if (k == 'p' || k == 'P' || k == KEY_ESCAPE) {
        if (state == PLAYING) { state = PAUSED; gui_timer(0, 0); }
        else if (state == PAUSED) { state = PLAYING; set_speed(speed_ms); }
        return;
    }
    if (state != PLAYING) return;
    switch (k) {
    case KEY_UP:    case 'w': case 'W': turn(0, -1); break;
    case KEY_DOWN:  case 's': case 'S': turn(0, 1);  break;
    case KEY_LEFT:  case 'a': case 'A': turn(-1, 0); break;
    case KEY_RIGHT: case 'd': case 'D': turn(1, 0);  break;
    }
}

int main(void) {
    if (gui_init() < 0) { printf("yilan: pencere sunucusu yok\n"); return 1; }
    win = gui_open("Yılan", GW * CELL, TOP + GH * CELL, 0);
    if (!win) return 1;
    rng = (uint64_t)uptime_ms() * 2654435761u + (uint64_t)time_now() + 1;
    load_record();
    reset();
    gui_timer(0, 0);
    render();
    for (;;) {
        struct gui_event ev;
        if (gui_wait(&ev) < 0) continue;
        switch (ev.type) {
        case GUI_EV_CLOSE: exit(0);
        case GUI_EV_KEY:
            if (!ev.pressed) continue;
            if (gui_ctrl(&ev, 'q')) exit(0);
            key(ev.key);
            break;
        case GUI_EV_TIMER:
            if (state != PLAYING) continue;
            tick();
            break;
        case GUI_EV_FOCUS:
            if (!ev.focus && state == PLAYING) { state = PAUSED; gui_timer(0, 0); }
            break;
        default: continue;
        }
        render();
    }
}

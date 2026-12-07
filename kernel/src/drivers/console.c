#include <console.h>
#include <font.h>
#include <utf8.h>
#include <string.h>
#include <spinlock.h>

/* Birden fazla cekirdek ayni anda yazabilir: konsol durumunu bir kilitle koruyoruz. */
static spinlock_t lock = SPINLOCK_INIT;

/* Her hucre: bir karakter ve rengi. Ekranin bir kopyasini tutariz; boylece
 * kaydirirken (yavas olan) ekran belleginden okuma yapmamiz gerekmez. */
struct cell { uint32_t cp; uint32_t fg; };

#define MAX_COLS 256
#define MAX_ROWS 128

static struct cell cells[MAX_ROWS][MAX_COLS];
static uint32_t origin_x, origin_y, cols, rows;
static uint32_t cur_x, cur_y;
static uint32_t fg = CONSOLE_TEXT, bg;
static bool     ready, cursor_visible = false;
static bool     suspended;          /* ekran pencere sunucusunda: sadece hucreleri guncelle */

static void clear_locked(void);

static void draw_cell(uint32_t cx, uint32_t cy) {
    if (suspended) return;
    struct cell *c = &cells[cy][cx];
    fb_draw_glyph(origin_x + cx * FONT_W, origin_y + cy * FONT_H, c->cp ? c->cp : ' ', c->fg, bg, 1);
}

static void draw_cursor(bool on) {
    if (!cursor_visible || cur_x >= cols || suspended) return;
    if (on) fb_fill_rect(origin_x + cur_x * FONT_W, origin_y + cur_y * FONT_H + FONT_H - 3, FONT_W, 2, CONSOLE_ACCENT);
    else    draw_cell(cur_x, cur_y);
}

void console_init(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t background) {
    origin_x = x; origin_y = y; bg = background;
    cols = w / FONT_W; rows = h / FONT_H;
    if (cols > MAX_COLS) cols = MAX_COLS;
    if (rows > MAX_ROWS) rows = MAX_ROWS;
    ready = true;
    clear_locked();
}

bool console_ready(void) { return ready; }

static void clear_locked(void) {
    memset(cells, 0, sizeof cells);
    if (!suspended) fb_fill_rect(origin_x, origin_y, cols * FONT_W, rows * FONT_H, bg);
    cur_x = cur_y = 0;
    draw_cursor(true);
}

void console_clear(void) {
    if (!ready) return;
    spin_lock_irqsave(&lock);
    clear_locked();
    spin_unlock_irqrestore(&lock);
}

void console_force_unlock(void) { lock.locked = 0; }

static void scroll(void) {
    memmove(&cells[0], &cells[1], sizeof(cells[0]) * (rows - 1));
    memset(&cells[rows - 1], 0, sizeof(cells[0]));
    for (uint32_t y = 0; y < rows; y++)
        for (uint32_t x = 0; x < cols; x++)
            draw_cell(x, y);
}

static void newline(void) {
    cur_x = 0;
    if (++cur_y >= rows) { scroll(); cur_y = rows - 1; }
}

/* ---- ANSI kacis dizileri: ESC [ sayilar komut ----
 * Kullanici programlari renk ve imlec icin bunlari kullanir (Linux terminalleri gibi):
 *   ESC[0m sifirla, ESC[31m kirmizi, 32 yesil, 33 sari, 34 mavi, 90 gri
 *   ESC[2J ekrani temizle, ESC[K satirin geri kalanini sil
 *   ESC[nD / ESC[nC imleci n sola / saga, ESC[?25l / ESC[?25h imleci gizle / goster */
static int      esc_state;          /* 0: normal, 1: ESC goruldu, 2: '[' goruldu */
static uint32_t esc_params[4];
static int      esc_count;
static bool     esc_private;

static void sgr(uint32_t code) {
    switch (code) {
    case 0:  case 39: fg = CONSOLE_TEXT; break;
    case 31: case 91: fg = CONSOLE_RED; break;
    case 32: case 92: fg = CONSOLE_GREEN; break;
    case 33: case 93: fg = CONSOLE_YELLOW; break;
    case 34: case 94: case 36: case 96: fg = CONSOLE_ACCENT; break;
    case 90: case 37: fg = CONSOLE_MUTED; break;
    case 97: fg = CONSOLE_TEXT; break;
    }
}

static void escape_final(uint32_t cp) {
    uint32_t n = esc_count ? esc_params[0] : 0;
    switch (cp) {
    case 'm':
        if (esc_count == 0) sgr(0);
        for (int i = 0; i < esc_count; i++) sgr(esc_params[i]);
        break;
    case 'J':
        if (n == 2) { memset(cells, 0, sizeof cells); fb_fill_rect(origin_x, origin_y, cols * FONT_W, rows * FONT_H, bg); cur_x = cur_y = 0; }
        break;
    case 'K':
        for (uint32_t x = cur_x; x < cols; x++) { cells[cur_y][x] = (struct cell){ 0, fg }; draw_cell(x, cur_y); }
        break;
    case 'D': { uint32_t k = n ? n : 1; cur_x = cur_x > k ? cur_x - k : 0; break; }
    case 'C': { uint32_t k = n ? n : 1; cur_x = cur_x + k < cols ? cur_x + k : cols - 1; break; }
    case 'H':
        cur_y = esc_count >= 1 && esc_params[0] ? esc_params[0] - 1 : 0;
        cur_x = esc_count >= 2 && esc_params[1] ? esc_params[1] - 1 : 0;
        if (cur_y >= rows) cur_y = rows - 1;
        if (cur_x >= cols) cur_x = cols - 1;
        break;
    case 'h': case 'l':
        if (esc_private && n == 25) cursor_visible = cp == 'h';
        break;
    }
}

/* Kacis dizisinin parcasiysa true */
static bool escape_feed(uint32_t cp) {
    if (esc_state == 0) {
        if (cp != 0x1B) return false;
        esc_state = 1;
        return true;
    }
    if (esc_state == 1) {
        if (cp == '[') { esc_state = 2; esc_count = 0; esc_private = false; esc_params[0] = 0; }
        else esc_state = 0;
        return true;
    }
    if (cp == '?' && esc_count == 0 && !esc_params[0]) { esc_private = true; return true; }
    if (cp >= '0' && cp <= '9') {
        if (esc_count == 0) esc_count = 1;
        if (esc_count <= 4) esc_params[esc_count - 1] = esc_params[esc_count - 1] * 10 + (cp - '0');
        return true;
    }
    if (cp == ';') {
        if (esc_count == 0) esc_count = 1;
        if (esc_count < 4) esc_params[esc_count++] = 0;
        return true;
    }
    esc_state = 0;
    escape_final(cp);
    return true;
}

static void putc_raw(uint32_t cp) {
    if (escape_feed(cp)) return;
    switch (cp) {
    case '\n': newline(); return;
    case '\r': cur_x = 0; return;
    case '\t': do { putc_raw(' '); } while (cur_x % 4); return;
    case '\b':
        if (cur_x > 0) cur_x--;
        else if (cur_y > 0) { cur_y--; cur_x = cols - 1; }
        cells[cur_y][cur_x] = (struct cell){ 0, fg };
        draw_cell(cur_x, cur_y);
        return;
    }
    if (cur_x >= cols) newline();
    cells[cur_y][cur_x] = (struct cell){ cp, fg };
    draw_cell(cur_x, cur_y);
    cur_x++;
}

void console_putc(uint32_t cp) {
    if (!ready) return;
    spin_lock_irqsave(&lock);
    draw_cursor(false);
    putc_raw(cp);
    draw_cursor(true);
    spin_unlock_irqrestore(&lock);
}

void console_write(const char *s) {
    console_write_n(s, strlen(s));
}

void console_write_n(const char *s, size_t len) {
    if (!ready) return;
    spin_lock_irqsave(&lock);
    draw_cursor(false);
    const char *end = s + len;
    while (s < end && *s) putc_raw(utf8_decode(&s));
    draw_cursor(true);
    spin_unlock_irqrestore(&lock);
}

/* Ekrani bir kullanici programi (pencere sunucusu) aldiginda konsol cizmeyi
 * birakir; yazilanlar hucrelerde birikir ve geri verildiginde hepsi cizilir. */
void console_set_suspended(bool s) {
    if (!ready) { suspended = s; return; }
    spin_lock_irqsave(&lock);
    suspended = s;
    spin_unlock_irqrestore(&lock);
}

void console_redraw(void) {
    if (!ready) return;
    spin_lock_irqsave(&lock);
    if (!suspended) {
        fb_fill_rect(origin_x, origin_y, cols * FONT_W, rows * FONT_H, bg);
        for (uint32_t y = 0; y < rows; y++)
            for (uint32_t x = 0; x < cols; x++)
                if (cells[y][x].cp) draw_cell(x, y);
        draw_cursor(true);
    }
    spin_unlock_irqrestore(&lock);
}

void console_set_color(uint32_t color) { fg = color; }
uint32_t console_get_color(void) { return fg; }

void console_set_cursor_visible(bool visible) {
    if (!ready) { cursor_visible = visible; return; }
    spin_lock_irqsave(&lock);
    draw_cursor(false);
    cursor_visible = visible;
    draw_cursor(true);
    spin_unlock_irqrestore(&lock);
}

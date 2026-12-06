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

static void clear_locked(void);

static void draw_cell(uint32_t cx, uint32_t cy) {
    struct cell *c = &cells[cy][cx];
    fb_draw_glyph(origin_x + cx * FONT_W, origin_y + cy * FONT_H, c->cp ? c->cp : ' ', c->fg, bg, 1);
}

static void draw_cursor(bool on) {
    if (!cursor_visible || cur_x >= cols) return;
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
    fb_fill_rect(origin_x, origin_y, cols * FONT_W, rows * FONT_H, bg);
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

static void putc_raw(uint32_t cp) {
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

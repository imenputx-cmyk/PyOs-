#include <fb.h>
#include <limine.h>
#include <string.h>

#define FONT_W 8
#define FONT_H 16
extern const uint8_t font8x16[128][16];

static uint8_t  *fb_addr;
static uint32_t  fb_w, fb_h, fb_pitch;   /* pitch: bir satirin bayt cinsinden uzunlugu */

void fb_init(struct limine_framebuffer *fb) {
    fb_addr  = fb->address;
    fb_w     = (uint32_t)fb->width;
    fb_h     = (uint32_t)fb->height;
    fb_pitch = (uint32_t)fb->pitch;
}

uint32_t fb_width(void)  { return fb_w; }
uint32_t fb_height(void) { return fb_h; }

void fb_put_pixel(uint32_t x, uint32_t y, uint32_t color) {
    if (x >= fb_w || y >= fb_h) return;
    *(uint32_t *)(fb_addr + y * fb_pitch + x * 4) = color;
}

void fb_fill_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color) {
    for (uint32_t j = y; j < y + h && j < fb_h; j++)
        for (uint32_t i = x; i < x + w && i < fb_w; i++)
            *(uint32_t *)(fb_addr + j * fb_pitch + i * 4) = color;
}

/* Yuvarlak koseli dikdortgen: modern/minimal gorunumun temel tasi. */
void fb_fill_round_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t r, uint32_t color) {
    for (uint32_t j = 0; j < h; j++) {
        for (uint32_t i = 0; i < w; i++) {
            int32_t cx = -1, cy = -1;                     /* bu piksel bir kosede mi? */
            if (i < r)          cx = (int32_t)r - 1;
            else if (i >= w - r) cx = (int32_t)(w - r);
            if (j < r)          cy = (int32_t)r - 1;
            else if (j >= h - r) cy = (int32_t)(h - r);
            if (cx >= 0 && cy >= 0) {
                int32_t dx = (int32_t)i - cx, dy = (int32_t)j - cy;
                if (dx * dx + dy * dy > (int32_t)(r * r)) continue;  /* kose disinda */
            }
            fb_put_pixel(x + i, y + j, color);
        }
    }
}

void fb_draw_char(uint32_t x, uint32_t y, char c, uint32_t color, uint32_t scale) {
    const uint8_t *glyph = font8x16[(uint8_t)c & 0x7F];
    for (uint32_t row = 0; row < FONT_H; row++)
        for (uint32_t col = 0; col < FONT_W; col++)
            if (glyph[row] & (0x80 >> col))
                fb_fill_rect(x + col * scale, y + row * scale, scale, scale, color);
}

void fb_draw_text(uint32_t x, uint32_t y, const char *s, uint32_t color, uint32_t scale) {
    for (; *s; s++, x += FONT_W * scale) fb_draw_char(x, y, *s, color, scale);
}

uint32_t fb_text_width(const char *s, uint32_t scale) {
    return (uint32_t)strlen(s) * FONT_W * scale;
}

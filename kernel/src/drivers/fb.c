#include <fb.h>
#include <font.h>
#include <utf8.h>
#include <limine.h>
#include <mm.h>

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
uint32_t fb_stride(void) { return fb_pitch; }
uint64_t fb_phys(void)   { return virt_to_phys_hhdm(fb_addr); }

void fb_put_pixel(uint32_t x, uint32_t y, uint32_t color) {
    if (x >= fb_w || y >= fb_h) return;
    *(volatile uint32_t *)(fb_addr + y * fb_pitch + x * 4) = color;
}

void fb_fill_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color) {
    if (x >= fb_w || y >= fb_h) return;
    if (x + w > fb_w) w = fb_w - x;
    if (y + h > fb_h) h = fb_h - y;
    for (uint32_t j = 0; j < h; j++) {
        volatile uint32_t *row = (volatile uint32_t *)(fb_addr + (y + j) * fb_pitch) + x;
        for (uint32_t i = 0; i < w; i++) row[i] = color;
    }
}

/* Yuvarlak koseli dikdortgen: modern/minimal gorunumun temel tasi. */
void fb_fill_round_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t r, uint32_t color) {
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    /* Orta kisim ve kenarlar dikdortgen, sadece 4 kose daire parcasi. */
    fb_fill_rect(x, y + r, w, h - 2 * r, color);
    for (uint32_t j = 0; j < r; j++) {
        /* Bu satirda koseden ne kadar iceri girmemiz gerektigini hesapla. */
        int32_t dy = (int32_t)r - (int32_t)j - 1;
        uint32_t inset = 0;
        while (inset < r) {
            int32_t dx = (int32_t)r - (int32_t)inset - 1;
            if (dx * dx + dy * dy <= (int32_t)(r * r)) break;
            inset++;
        }
        fb_fill_rect(x + inset, y + j,         w - 2 * inset, 1, color);
        fb_fill_rect(x + inset, y + h - 1 - j, w - 2 * inset, 1, color);
    }
}

void fb_draw_glyph(uint32_t x, uint32_t y, uint32_t cp, uint32_t fg, uint32_t bg, uint32_t scale) {
    const uint8_t *glyph = font_glyph(cp);
    for (uint32_t row = 0; row < FONT_H; row++) {
        for (uint32_t col = 0; col < FONT_W; col++) {
            uint32_t on = glyph[row] & (0x80 >> col);
            if (!on && bg == FB_TRANSPARENT) continue;
            uint32_t c = on ? fg : bg;
            if (scale == 1) fb_put_pixel(x + col, y + row, c);
            else fb_fill_rect(x + col * scale, y + row * scale, scale, scale, c);
        }
    }
}

void fb_draw_text(uint32_t x, uint32_t y, const char *s, uint32_t color, uint32_t scale) {
    while (*s) {
        fb_draw_glyph(x, y, utf8_decode(&s), color, FB_TRANSPARENT, scale);
        x += FONT_W * scale;
    }
}

uint32_t fb_text_width(const char *s, uint32_t scale) {
    return (uint32_t)utf8_length(s) * FONT_W * scale;
}

/* fb.h - Framebuffer (ekran bellegi) cizim fonksiyonlari.
 * Ekran, her biri 32 bitlik renk olan piksellerden olusan bir dizidir.
 * Bu diziye yazdigimiz her sey aninda ekranda gorunur. */
#pragma once
#include <stdint.h>

#define RGB(r, g, b) (((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b))

struct limine_framebuffer;

void     fb_init(struct limine_framebuffer *fb);
uint32_t fb_width(void);
uint32_t fb_height(void);
void     fb_put_pixel(uint32_t x, uint32_t y, uint32_t color);
void     fb_fill_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color);
void     fb_fill_round_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t r, uint32_t color);
void     fb_draw_char(uint32_t x, uint32_t y, char c, uint32_t color, uint32_t scale);
void     fb_draw_text(uint32_t x, uint32_t y, const char *s, uint32_t color, uint32_t scale);
uint32_t fb_text_width(const char *s, uint32_t scale);

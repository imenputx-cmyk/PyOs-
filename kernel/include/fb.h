/* fb.h - Framebuffer (ekran bellegi) cizim fonksiyonlari.
 * Ekran, her biri 32 bitlik renk olan piksellerden olusan bir dizidir.
 * Bu diziye yazdigimiz her sey aninda ekranda gorunur. */
#pragma once
#include <stdint.h>
#include <stdbool.h>

#define RGB(r, g, b) (((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b))

struct limine_framebuffer;

void     fb_init(struct limine_framebuffer *fb);
uint32_t fb_width(void);
uint32_t fb_stride(void);               /* bir satirin bayt uzunlugu */
uint64_t fb_phys(void);                 /* ekran belleginin fiziksel adresi */
uint32_t fb_height(void);
/* Cozunurluk degistir (Bochs/QEMU VBE ekran karti). 0, -E_NOSYS (kart desteklemiyor) ya da -E_INVAL.
 * Cekirdek konsolu sadece acilis cozunurlugunde cizer: fb_restore_boot_mode() ile geri donulur. */
int      fb_set_mode(uint32_t w, uint32_t h);
void     fb_restore_boot_mode(void);
bool     fb_can_set_mode(void);
void     fb_put_pixel(uint32_t x, uint32_t y, uint32_t color);
void     fb_fill_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color);
void     fb_fill_round_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t r, uint32_t color);
/* Tek karakter: bg == FB_TRANSPARENT ise arka plan boyanmaz. */
void     fb_draw_glyph(uint32_t x, uint32_t y, uint32_t codepoint, uint32_t fg, uint32_t bg, uint32_t scale);
/* UTF-8 metin (Turkce karakterler dahil). */
void     fb_draw_text(uint32_t x, uint32_t y, const char *utf8, uint32_t color, uint32_t scale);
uint32_t fb_text_width(const char *utf8, uint32_t scale);

#define FB_TRANSPARENT 0xFF000000u

/* gfx.h - Piksel tamponuna cizim (pencere sunucusu ve uygulamalar ortak kullanir).
 *
 * Bir "tuval" (canvas) 32 bitlik piksellerden olusan bir dizidir: 0x00RRGGBB.
 * Her cizim fonksiyonu tuvalin kirpma (clip) dikdortgeninin disina tasmaz;
 * boylece pencerenin sadece degisen ya da gorunen parcasini cizebiliriz. */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define RGB(r, g, b) (((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b))

/* Tema: koyu, sade (cekirdek konsoluyla ayni renkler) */
#define TH_DESK      RGB(0x16, 0x18, 0x1d)   /* en koyu zemin */
#define TH_BG        RGB(0x1f, 0x22, 0x29)   /* pencere zemini */
#define TH_PANEL     RGB(0x27, 0x2b, 0x34)   /* cubuklar, dugmeler */
#define TH_HOVER     RGB(0x33, 0x38, 0x44)
#define TH_BORDER    RGB(0x3a, 0x3f, 0x4b)
#define TH_TEXT      RGB(0xec, 0xee, 0xf2)
#define TH_MUTED     RGB(0x8a, 0x90, 0x9c)
#define TH_ACCENT    RGB(0x5b, 0x8c, 0xff)
#define TH_GREEN     RGB(0x4c, 0xc3, 0x8a)
#define TH_YELLOW    RGB(0xf2, 0xc1, 0x4e)
#define TH_RED       RGB(0xff, 0x6b, 0x6b)
#define TH_SELECT    RGB(0x2c, 0x3e, 0x66)   /* secili satir */

#define FONT_W 8
#define FONT_H 16

struct rect { int x, y, w, h; };

struct canvas {
    uint32_t   *px;
    int         w, h, stride;          /* stride: bir satirda kac piksel (>= w) */
    struct rect clip;
};

static inline struct rect rect_make(int x, int y, int w, int h) { return (struct rect){ x, y, w, h }; }
static inline bool rect_empty(struct rect r) { return r.w <= 0 || r.h <= 0; }
static inline bool rect_has(struct rect r, int x, int y) { return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h; }
struct rect rect_intersect(struct rect a, struct rect b);
struct rect rect_union(struct rect a, struct rect b);

void gfx_init(struct canvas *c, uint32_t *px, int w, int h, int stride);
void gfx_clip(struct canvas *c, struct rect r);       /* kirpmayi r ile tuvalin kesisimi yap */
void gfx_unclip(struct canvas *c);                    /* tum tuval */

uint32_t gfx_mix(uint32_t a, uint32_t b, int alpha);  /* alpha 0: a, 255: b */
void gfx_fill(struct canvas *c, int x, int y, int w, int h, uint32_t color);
void gfx_shade(struct canvas *c, int x, int y, int w, int h, uint32_t color, int alpha);  /* yari saydam */
void gfx_frame(struct canvas *c, int x, int y, int w, int h, uint32_t color);           /* 1 piksel kenar */
void gfx_round(struct canvas *c, int x, int y, int w, int h, int r, uint32_t color);     /* yuvarlak koseli */
void gfx_line(struct canvas *c, int x0, int y0, int x1, int y1, uint32_t color);
void gfx_disc(struct canvas *c, int cx, int cy, int r, uint32_t color);                 /* dolu daire */
void gfx_blit(struct canvas *c, int x, int y, const uint32_t *src, int w, int h, int src_stride);

/* Yazi: 8x16 font, UTF-8. Donus: yazinin bittigi x. */
int  gfx_glyph(struct canvas *c, int x, int y, uint32_t cp, uint32_t color);
int  gfx_text(struct canvas *c, int x, int y, const char *utf8, uint32_t color);
int  gfx_text_n(struct canvas *c, int x, int y, const char *utf8, size_t bytes, uint32_t color);
int  gfx_text_big(struct canvas *c, int x, int y, const char *utf8, uint32_t color, int scale);
int  gfx_text_width(const char *utf8);                /* piksel */
/* Sigmayan yaziyi "..." ile kisalt ve ciz */
int  gfx_text_fit(struct canvas *c, int x, int y, const char *utf8, int max_w, uint32_t color);

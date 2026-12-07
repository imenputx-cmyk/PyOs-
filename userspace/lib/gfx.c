/* gfx.c - Piksel tamponuna cizim fonksiyonlari. */
#include <gfx.h>
#include <font.h>
#include <utf8.h>
#include <string.h>

static inline int min_i(int a, int b) { return a < b ? a : b; }
static inline int max_i(int a, int b) { return a > b ? a : b; }

struct rect rect_intersect(struct rect a, struct rect b) {
    int x0 = max_i(a.x, b.x), y0 = max_i(a.y, b.y);
    int x1 = min_i(a.x + a.w, b.x + b.w), y1 = min_i(a.y + a.h, b.y + b.h);
    if (x1 <= x0 || y1 <= y0) return (struct rect){ 0, 0, 0, 0 };
    return (struct rect){ x0, y0, x1 - x0, y1 - y0 };
}

struct rect rect_union(struct rect a, struct rect b) {
    if (rect_empty(a)) return b;
    if (rect_empty(b)) return a;
    int x0 = min_i(a.x, b.x), y0 = min_i(a.y, b.y);
    int x1 = max_i(a.x + a.w, b.x + b.w), y1 = max_i(a.y + a.h, b.y + b.h);
    return (struct rect){ x0, y0, x1 - x0, y1 - y0 };
}

void gfx_init(struct canvas *c, uint32_t *px, int w, int h, int stride) {
    c->px = px; c->w = w; c->h = h; c->stride = stride;
    gfx_unclip(c);
}

void gfx_unclip(struct canvas *c) { c->clip = (struct rect){ 0, 0, c->w, c->h }; }

void gfx_clip(struct canvas *c, struct rect r) {
    c->clip = rect_intersect(r, (struct rect){ 0, 0, c->w, c->h });
}

uint32_t gfx_mix(uint32_t a, uint32_t b, int alpha) {
    uint32_t rb = ((a & 0xFF00FF) * (uint32_t)(255 - alpha) + (b & 0xFF00FF) * (uint32_t)alpha) >> 8;
    uint32_t g  = ((a & 0x00FF00) * (uint32_t)(255 - alpha) + (b & 0x00FF00) * (uint32_t)alpha) >> 8;
    return (rb & 0xFF00FF) | (g & 0x00FF00);
}

void gfx_fill(struct canvas *c, int x, int y, int w, int h, uint32_t color) {
    struct rect r = rect_intersect((struct rect){ x, y, w, h }, c->clip);
    for (int j = 0; j < r.h; j++) {
        uint32_t *row = c->px + (size_t)(r.y + j) * c->stride + r.x;
        for (int i = 0; i < r.w; i++) row[i] = color;
    }
}

void gfx_shade(struct canvas *c, int x, int y, int w, int h, uint32_t color, int alpha) {
    struct rect r = rect_intersect((struct rect){ x, y, w, h }, c->clip);
    for (int j = 0; j < r.h; j++) {
        uint32_t *row = c->px + (size_t)(r.y + j) * c->stride + r.x;
        for (int i = 0; i < r.w; i++) row[i] = gfx_mix(row[i], color, alpha);
    }
}

void gfx_frame(struct canvas *c, int x, int y, int w, int h, uint32_t color) {
    gfx_fill(c, x, y, w, 1, color);
    gfx_fill(c, x, y + h - 1, w, 1, color);
    gfx_fill(c, x, y, 1, h, color);
    gfx_fill(c, x + w - 1, y, 1, h, color);
}

void gfx_round(struct canvas *c, int x, int y, int w, int h, int r, uint32_t color) {
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    gfx_fill(c, x, y + r, w, h - 2 * r, color);
    for (int j = 0; j < r; j++) {
        int dy = r - j - 1, inset = 0;
        while (inset < r) {
            int dx = r - inset - 1;
            if (dx * dx + dy * dy <= r * r) break;
            inset++;
        }
        gfx_fill(c, x + inset, y + j, w - 2 * inset, 1, color);
        gfx_fill(c, x + inset, y + h - 1 - j, w - 2 * inset, 1, color);
    }
}

static inline void plot(struct canvas *c, int x, int y, uint32_t color) {
    if (rect_has(c->clip, x, y)) c->px[(size_t)y * c->stride + x] = color;
}

void gfx_line(struct canvas *c, int x0, int y0, int x1, int y1, uint32_t color) {
    /* Bresenham: hep tam sayilarla */
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
    int dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        plot(c, x0, y0, color);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void gfx_disc(struct canvas *c, int cx, int cy, int r, uint32_t color) {
    for (int dy = -r; dy <= r; dy++) {
        int w = 0;
        while ((w + 1) * (w + 1) + dy * dy <= r * r) w++;
        gfx_fill(c, cx - w, cy + dy, 2 * w + 1, 1, color);
    }
}

void gfx_blit(struct canvas *c, int x, int y, const uint32_t *src, int w, int h, int src_stride) {
    struct rect r = rect_intersect((struct rect){ x, y, w, h }, c->clip);
    for (int j = 0; j < r.h; j++)
        memcpy(c->px + (size_t)(r.y + j) * c->stride + r.x,
               src + (size_t)(r.y - y + j) * src_stride + (r.x - x), (size_t)r.w * 4);
}

/* ---- Yazi ---- */

int gfx_glyph(struct canvas *c, int x, int y, uint32_t cp, uint32_t color) {
    struct rect r = rect_intersect((struct rect){ x, y, FONT_W, FONT_H }, c->clip);
    if (rect_empty(r)) return x + FONT_W;
    const uint8_t *g = font_glyph(cp);
    for (int row = r.y - y; row < r.y - y + r.h; row++) {
        uint8_t bits = g[row];
        if (!bits) continue;
        uint32_t *line = c->px + (size_t)(y + row) * c->stride;
        for (int col = r.x - x; col < r.x - x + r.w; col++)
            if (bits & (0x80 >> col)) line[x + col] = color;
    }
    return x + FONT_W;
}

int gfx_text_n(struct canvas *c, int x, int y, const char *s, size_t bytes, uint32_t color) {
    const char *end = s + bytes;
    while (s < end && *s) x = gfx_glyph(c, x, y, utf8_decode(&s), color);
    return x;
}

int gfx_text(struct canvas *c, int x, int y, const char *s, uint32_t color) {
    return gfx_text_n(c, x, y, s, strlen(s), color);
}

int gfx_text_big(struct canvas *c, int x, int y, const char *s, uint32_t color, int scale) {
    while (*s) {
        const uint8_t *g = font_glyph(utf8_decode(&s));
        for (int row = 0; row < FONT_H; row++)
            for (int col = 0; col < FONT_W; col++)
                if (g[row] & (0x80 >> col)) gfx_fill(c, x + col * scale, y + row * scale, scale, scale, color);
        x += FONT_W * scale;
    }
    return x;
}

int gfx_text_width(const char *s) { return (int)utf8_length(s) * FONT_W; }

int gfx_text_fit(struct canvas *c, int x, int y, const char *s, int max_w, uint32_t color) {
    int chars = max_w / FONT_W;
    if ((int)utf8_length(s) <= chars) return gfx_text(c, x, y, s, color);
    if (chars < 3) return x;
    int n = 0;
    while (*s && n < chars - 3) { x = gfx_glyph(c, x, y, utf8_decode(&s), color); n++; }
    for (int i = 0; i < 3; i++) x = gfx_glyph(c, x, y, '.', color);
    return x;
}

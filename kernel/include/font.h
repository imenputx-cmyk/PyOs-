/* font.h - 8x16 bitmap font. Her karakter 16 satir, her satir 8 bitlik bir desen. */
#pragma once
#include <stdint.h>

#define FONT_W 8
#define FONT_H 16

struct font_map_entry { uint32_t codepoint; uint16_t glyph; };

extern const uint8_t font_glyphs[][16];
extern const struct font_map_entry font_map[];
extern const uint32_t font_map_len;

/* Unicode kod noktasina ait deseni bulur; yoksa '?' deseni doner. */
const uint8_t *font_glyph(uint32_t codepoint);

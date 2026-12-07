#include <font.h>

/* font_map siralidir: ikili arama (binary search) ile hizlica buluruz. */
static int find(uint32_t cp) {
    int lo = 0, hi = (int)font_map_len - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (font_map[mid].codepoint == cp) return font_map[mid].glyph;
        if (font_map[mid].codepoint < cp) lo = mid + 1; else hi = mid - 1;
    }
    return -1;
}

const uint8_t *font_glyph(uint32_t cp) {
    static int ascii_cache[128];
    static int cache_ready = 0;
    if (!cache_ready) {
        for (int i = 0; i < 128; i++) ascii_cache[i] = find((uint32_t)i);
        cache_ready = 1;
    }
    int g = cp < 128 ? ascii_cache[cp] : find(cp);
    if (g < 0) g = find('?');
    return font_glyphs[g];
}

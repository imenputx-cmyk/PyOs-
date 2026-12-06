/* utf8.h - UTF-8 metin kodlamasi.
 * UTF-8'de ASCII karakterler 1 bayt, Turkce harfler (c, g, s...) 2 bayt yer kaplar.
 * Ekrana cizerken her karakterin Unicode numarasina (kod noktasi) ihtiyacimiz var. */
#pragma once
#include <stdint.h>
#include <stddef.h>

/* *s'den bir karakter okur, *s'yi ilerletir. Bozuk baytta U+FFFD dondurur. */
uint32_t utf8_decode(const char **s);
/* Kod noktasini out'a yazar (en fazla 4 bayt), yazilan bayt sayisini dondurur. */
size_t   utf8_encode(uint32_t cp, char *out);
/* Metindeki karakter (bayt degil) sayisi. */
size_t   utf8_length(const char *s);

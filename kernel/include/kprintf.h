/* kprintf.h - Cekirdegin printf'i. Hem ekrana hem seri porta yazar.
 * Desteklenen bicimler: %d %i %u %x %X %p %s %c %%
 * Uzunluk: l, ll, z     Genislik/dolgu: %5d, %-10s, %08x */
#pragma once
#include <stdarg.h>
#include <stddef.h>
#include <format.h>

enum log_level { LOG_INFO, LOG_OK, LOG_WARN, LOG_ERROR };

void kprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void kvprintf(const char *fmt, va_list ap);
void kwrite(const char *buf, size_t len);   /* ham metin (kullanici programlarinin ciktisi) */

/* "[ TAMAM ] mesaj" gibi renkli, etiketli bir satir yazar. */
void klog(enum log_level level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

/* Panik sirasinda: kilit baska bir yerde tutuluyor olsa bile yazmaya izin ver. */
void kprintf_force_unlock(void);

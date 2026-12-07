/* console.h - Ekranda kaydirilabilen metin konsolu.
 * Ekranin bir bolgesini karakter izgarasi gibi kullanir; satir dolunca yukari kaydirir. */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <fb.h>

/* Konsol renkleri (modern / minimal palet) */
#define CONSOLE_TEXT    RGB(0xec, 0xee, 0xf2)
#define CONSOLE_MUTED   RGB(0x8a, 0x90, 0x9c)
#define CONSOLE_ACCENT  RGB(0x5b, 0x8c, 0xff)
#define CONSOLE_GREEN   RGB(0x4c, 0xc3, 0x8a)
#define CONSOLE_YELLOW  RGB(0xf2, 0xc1, 0x4e)
#define CONSOLE_RED     RGB(0xff, 0x6b, 0x6b)

void     console_init(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t bg);
bool     console_ready(void);
void     console_putc(uint32_t codepoint);      /* tek karakter (\n, \b, \t, \r destekli) */
void     console_write(const char *utf8);
void     console_write_n(const char *utf8, size_t len);
void     console_force_unlock(void);
void     console_clear(void);
void     console_set_color(uint32_t fg);
uint32_t console_get_color(void);
void     console_set_cursor_visible(bool visible);
void     console_set_suspended(bool suspended);   /* ekran baskasinda: cizme */
void     console_redraw(void);                    /* tum hucreleri yeniden ciz */
void     screen_restore(void);                    /* main.c: cerceve + konsolu yeniden ciz */

/* panic.h - Kurtarilamaz bir hata olunca sistemi guvenle durdurur
 * ve ekrana ne oldugunu yazar ("mavi ekran"in bizdeki karsiligi). */
#pragma once
struct regs;

__attribute__((noreturn)) void panic(const char *fmt, ...);
__attribute__((noreturn)) void panic_exception(struct regs *r);
void panic_init(void);   /* diger cekirdekleri durdurma kesmesini kaydeder */

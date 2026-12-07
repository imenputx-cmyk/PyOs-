/* io.h - x86 G/C portlarina erisim.
 * x86 islemcilerde bazi aygitlar (seri port, klavye...) bellekten degil
 * "port" denen ozel adreslerden konusulur. in/out komutlari bunu yapar. */
#pragma once
#include <stdint.h>

static inline void outb(uint16_t port, uint8_t value) {
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t inb(uint16_t port) {
    uint8_t value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline void outw(uint16_t port, uint16_t value) {
    __asm__ volatile ("outw %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint16_t inw(uint16_t port) {
    uint16_t value;
    __asm__ volatile ("inw %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

/* Islemciyi kesme gelene kadar uyutur; sonsuz donguyu enerji yakmadan yapar. */
__attribute__((noreturn)) static inline void halt_forever(void) {
    for (;;) __asm__ volatile ("cli; hlt");
}

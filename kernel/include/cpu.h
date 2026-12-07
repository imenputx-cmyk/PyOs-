/* cpu.h - Islemciye ozel komutlar icin kucuk yardimcilar. */
#pragma once
#include <stdint.h>
#include <stdbool.h>

static inline void cpuid(uint32_t leaf, uint32_t sub, uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d) {
    __asm__ volatile ("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf), "c"(sub));
}

/* MSR: "model'e ozel yazmac". Islemcinin gelismis ayarlari buradan yapilir. */
static inline uint64_t rdmsr(uint32_t msr) {
    uint32_t lo, hi;
    __asm__ volatile ("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((uint64_t)hi << 32) | lo;
}
static inline void wrmsr(uint32_t msr, uint64_t v) {
    __asm__ volatile ("wrmsr" : : "c"(msr), "a"((uint32_t)v), "d"((uint32_t)(v >> 32)));
}

static inline uint64_t read_cr2(void) { uint64_t v; __asm__ volatile ("mov %%cr2, %0" : "=r"(v)); return v; }
static inline uint64_t read_cr3(void) { uint64_t v; __asm__ volatile ("mov %%cr3, %0" : "=r"(v)); return v; }
static inline void write_cr3(uint64_t v) { __asm__ volatile ("mov %0, %%cr3" : : "r"(v) : "memory"); }
static inline void invlpg(uint64_t addr) { __asm__ volatile ("invlpg (%0)" : : "r"(addr) : "memory"); }

static inline void interrupts_enable(void)  { __asm__ volatile ("sti" ::: "memory"); }
static inline void interrupts_disable(void) { __asm__ volatile ("cli" ::: "memory"); }
static inline bool interrupts_enabled(void) {
    uint64_t f; __asm__ volatile ("pushfq; pop %0" : "=r"(f)); return f & (1 << 9);
}
/* Kesmeleri kapat, onceki durumu dondur / geri yukle. */
static inline uint64_t irq_save(void) {
    uint64_t f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) : : "memory"); return f;
}
static inline void irq_restore(uint64_t f) {
    if (f & (1 << 9)) __asm__ volatile ("sti" ::: "memory");
}

/* FPU/SSE: kayan noktali sayi ve SSE yazmaclari (x87, XMM0-15, MXCSR).
 * Cekirdek bu yazmaclari hic kullanmaz (-mno-sse); sadece gorev degisiminde
 * kullanici programlarininkileri 512 baytlik bir alana kaydeder ve geri yukler. */
#define FPU_AREA_SIZE 512
static inline void fpu_cpu_init(void) {
    uint64_t cr0, cr4;
    __asm__ volatile ("mov %%cr0, %0" : "=r"(cr0));
    cr0 &= ~((1ull << 2) | (1ull << 3));         /* EM=0 (FPU var), TS=0 */
    cr0 |= (1ull << 1) | (1ull << 5);            /* MP=1, NE=1 (hatalar kesme olarak) */
    __asm__ volatile ("mov %0, %%cr0" : : "r"(cr0));
    __asm__ volatile ("mov %%cr4, %0" : "=r"(cr4));
    cr4 |= (1ull << 9) | (1ull << 10);           /* OSFXSR (SSE acik), OSXMMEXCPT (#XM) */
    __asm__ volatile ("mov %0, %%cr4" : : "r"(cr4));
    __asm__ volatile ("fninit");
}
static inline void fpu_save(void *area)    { __asm__ volatile ("fxsave64 (%0)"  : : "r"(area) : "memory"); }
static inline void fpu_restore(void *area) { __asm__ volatile ("fxrstor64 (%0)" : : "r"(area) : "memory"); }

/* Bir sonraki kesmeye kadar uyu (kesmeler acik olmali). */
static inline void cpu_wait(void) { __asm__ volatile ("sti; hlt" ::: "memory"); }
static inline void cpu_pause(void) { __asm__ volatile ("pause"); }

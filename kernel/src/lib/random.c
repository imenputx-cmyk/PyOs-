/* random.c - Rastgelelik havuzu (aciklama random.h'de). */
#include <random.h>
#include <cpu.h>
#include <rtc.h>
#include <string.h>

#define POOL_WORDS 32

static uint64_t pool[POOL_WORDS];
static uint64_t counter;
static bool     has_rdrand, has_rdseed;

static inline uint64_t rdtsc(void) {
    uint32_t lo, hi;
    __asm__ volatile ("rdtsc" : "=a"(lo), "=d"(hi));
    return (uint64_t)hi << 32 | lo;
}

static inline uint64_t rotl(uint64_t x, int r) { return x << r | x >> (64 - r); }

/* Donanim ureteci: basarisiz olabilir (o zaman 0 dondurur, sorun degil) */
static uint64_t hw_random(void) {
    uint64_t v = 0;
    unsigned char ok = 0;
    for (int i = 0; i < 10 && !ok; i++) {
        if (has_rdseed) __asm__ volatile ("rdseed %0; setc %1" : "=r"(v), "=qm"(ok));
        else if (has_rdrand) __asm__ volatile ("rdrand %0; setc %1" : "=r"(v), "=qm"(ok));
        else break;
    }
    return ok ? v : 0;
}

void entropy_add(uint64_t value) {
    /* Ayni anda birkac islemci yazabilir; bir karistirma kaybolsa da zararsiz */
    uint64_t n = __atomic_fetch_add(&counter, 1, __ATOMIC_RELAXED);
    uint64_t x = (rdtsc() ^ value ^ n) * 0x9E3779B97F4A7C15ull;
    uint64_t *w = &pool[n % POOL_WORDS];
    *w = rotl(*w, 23) ^ x ^ (x >> 29);
}

void entropy_init(void) {
    uint32_t a, b, c, d;
    cpuid(1, 0, &a, &b, &c, &d);
    has_rdrand = c & (1u << 30);
    cpuid(0, 0, &a, &b, &c, &d);
    if (a >= 7) { cpuid(7, 0, &a, &b, &c, &d); has_rdseed = b & (1u << 18); }
    entropy_add((uint64_t)rtc_now());
    for (int i = 0; i < POOL_WORDS; i++) entropy_add(hw_random());
}

size_t entropy_get(void *out, size_t len) {
    if (len > ENTROPY_MAX) len = ENTROPY_MAX;
    uint64_t tmp[ENTROPY_MAX / 8];
    for (size_t i = 0; i < ENTROPY_MAX / 8; i++) {
        entropy_add(hw_random());                 /* her okumada havuz da degissin */
        tmp[i] = pool[i % POOL_WORDS] ^ rotl(rdtsc(), (int)(i % 63) + 1) ^ hw_random();
    }
    memcpy(out, tmp, len);
    return len;
}

/* hesap - Islemciyi yoran bir program: asal sayilari sayar.
 * Hic uyumadigi halde diger programlar da calismaya devam eder: zamanlayici
 * onu her 10 ms'de bir durdurup siradakine gecer (onleyici cok gorevlilik). */
#include <pyos.h>

static int is_prime(uint32_t n) {
    if (n < 2) return 0;
    for (uint32_t d = 2; d * d <= n; d++) if (n % d == 0) return 0;
    return 1;
}

int main(void) {
    long pid = getpid(), start = uptime_ms();
    uint64_t seen = 0;
    uint32_t count = 0, limit = 3000000;
    printf("hesap (süreç %ld): 0-%u arası asal sayılar sayılıyor...\n", pid, limit);
    for (uint32_t n = 0; n < limit; n++) {
        count += is_prime(n);
        if ((n & 1023) == 0) seen |= 1ull << cpu_id();
    }
    char cpus[64] = "", *p = cpus;
    for (int c = 0; c < 64; c++)
        if (seen & (1ull << c)) p += snprintf(p, cpus + sizeof cpus - p, "%s%d", p == cpus ? "" : ",", c);
    printf("hesap (süreç %ld): %u asal bulundu, %ld ms sürdü, çalıştığı çekirdekler: %s\n",
           pid, count, uptime_ms() - start, cpus);
    return 0;
}

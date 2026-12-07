/* ping - Bir bilgisayara ICMP "yanki" istegi gonderip cevap suresini olcer.
 *
 *   ping 10.0.2.2        4 istek
 *   ping -c 10 ornek.com 10 istek
 * Ctrl+C ile durdurulabilir. */
#include <pyos.h>

int main(int argc, char **argv) {
    int count = 4;
    const char *host = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-c") == 0 && i + 1 < argc) count = atoi(argv[++i]);
        else host = argv[i];
    }
    if (!host || count <= 0) { printf("Kullanım: ping [-c sayı] <adres>\n"); return 1; }
    uint32_t ip;
    int err = net_resolve(host, &ip);
    if (err < 0) { printf("ping: %s bulunamadı: %s\n", host, strerror(-err)); return 1; }
    char s[16];
    printf("%s (%s) adresine ping:\n", host, net_ip_str(ip, s));
    int ok = 0;
    long min = 0, max = 0, sum = 0;
    for (int i = 1; i <= count; i++) {
        long start = uptime_ms();
        long t = net_ping(ip, i, 2000);
        if (t >= 0) {
            printf("  %s: sıra=%d süre=%ld ms\n", s, i, t);
            if (!ok || t < min) min = t;
            if (!ok || t > max) max = t;
            sum += t; ok++;
        } else {
            printf("  sıra=%d: %s\n", i, strerror((int)-t));
        }
        long spent = uptime_ms() - start;
        if (i < count && spent < 1000) sleep_ms((uint64_t)(1000 - spent));
    }
    printf("%d gönderildi, %d cevap geldi (%%%d kayıp)", count, ok, (count - ok) * 100 / count);
    if (ok) printf(", süre en az/ort/en çok = %ld/%ld/%ld ms", min, sum / ok, max);
    printf("\n");
    return ok ? 0 : 1;
}

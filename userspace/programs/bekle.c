/* bekle - Verilen sure kadar bekler (Unix'teki sleep gibi).
 *
 *   bekle 5       5 saniye uyur
 *   bekle -y 5    5 saniye islemciyi mesgul ederek bekler (Ctrl+C denemesi icin)
 *
 * Ctrl+C ile yarida durdurulabilir. */
#include <pyos.h>

int main(int argc, char **argv) {
    bool busy = argc > 1 && strcmp(argv[1], "-y") == 0;
    const char *arg = argc > (busy ? 2 : 1) ? argv[busy ? 2 : 1] : NULL;
    if (!arg) { printf("Kullanım: bekle [-y] <saniye>\n"); return 1; }
    long sec = 0;
    for (const char *p = arg; *p >= '0' && *p <= '9'; p++) sec = sec * 10 + (*p - '0');
    printf("%ld saniye bekleniyor%s... (durdurmak için Ctrl+C)\n", sec, busy ? " (meşgul)" : "");
    long end = uptime_ms() + sec * 1000;
    if (busy) { while (uptime_ms() < end) { } }
    else sleep_ms((uint64_t)sec * 1000);
    printf("bekleme bitti\n");
    return 0;
}

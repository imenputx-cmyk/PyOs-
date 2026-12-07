/* merhaba - Ilk kullanici programimiz. */
#include <pyos.h>

int main(int argc, char **argv) {
    printf("Merhaba! Ben %ld numaralı süreç, %ld. çekirdekte çalışıyorum.\n", getpid(), cpu_id());
    if (argc > 1) {                               /* kabuktan gelen argumanlar */
        printf("  Bana %d argüman verildi:", argc - 1);
        for (int i = 1; i < argc; i++) printf(" [%s]", argv[i]);
        printf("\n");
    }
    for (int i = 1; i <= 3; i++) {
        sleep_ms(300);
        printf("  merhaba (süreç %ld): %d/3, şimdi %ld. çekirdekteyim\n", getpid(), i, cpu_id());
    }
    printf("merhaba (süreç %ld): hoşça kal!\n", getpid());
    return 0;
}

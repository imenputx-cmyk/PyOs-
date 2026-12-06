/* hata - Bilerek hata yapan program. Cekirdek onu kapatir ama sistem calismaya devam eder:
 * kullanici programlari birbirinden ve cekirdekten yalitilmistir. */
#include <pyos.h>

int main(void) {
    printf("hata (süreç %ld): çekirdeğin belleğini okumayı deniyorum...\n", getpid());
    volatile uint64_t *kernel = (volatile uint64_t *)0xffffffff80000000ull;
    printf("Okudum: %lx (bunu görmemelisiniz!)\n", *kernel);
    return 0;
}

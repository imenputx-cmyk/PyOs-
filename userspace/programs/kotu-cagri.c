/* kotu-cagri - Cekirdege gecersiz bir adres veren program. Cekirdek adresi
 * kontrol eder, programi cokertmeden hata kodu dondurur. */
#include <pyos.h>

int main(void) {
    long r = write(1, (const void *)0xffffffff80000000ull, 16);
    printf("kotu-cagri: çekirdek belleğini yazdırma denemesi -> %ld (beklenen: -%d, E_FAULT)\n", r, E_FAULT);
    r = write(1, (const void *)0x1000, 16);
    printf("kotu-cagri: eşlenmemiş adres -> %ld\n", r);
    r = syscall3(999, 0, 0, 0);
    printf("kotu-cagri: olmayan sistem çağrısı -> %ld (beklenen: -%d, E_NOSYS)\n", r, E_NOSYS);
    return 0;
}

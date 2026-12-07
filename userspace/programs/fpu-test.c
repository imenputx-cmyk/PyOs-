/* fpu-test - Kayan noktali sayi ve SSE yazmaclarinin gorev degisiminde korundugunu dener.
 *
 * Her kopya XMM15 yazmacina kendine ozel bir deger koyar, sonra binlerce kez
 * sirasini baska gorevlere birakir. Cekirdek yazmaclari saklamasaydi, baska bir
 * programin degeri buraya karisirdi. Ayrica pi sayisini seri toplamiyla hesaplar. */
#include <pyos.h>
#include <math.h>

static void set_xmm15(double v) { __asm__ volatile ("movsd %0, %%xmm15" : : "m"(v) : "xmm15"); }
static double get_xmm15(void)   { double v; __asm__ volatile ("movsd %%xmm15, %0" : "=m"(v)); return v; }

int main(void) {
    double mine = 1000.0 + (double)getpid() / 7.0;
    int errors = 0;

    /* pi^2 / 6 = 1 + 1/4 + 1/9 + ... (Basel problemi) */
    double sum = 0;
    for (int k = 1; k <= 200000; k++) {
        sum += 1.0 / ((double)k * (double)k);
        if (k % 1000 == 0) {
            set_xmm15(mine);
            yield();                                   /* baska gorevler calissin */
            for (volatile int i = 0; i < 2000; i++) { }
            if (get_xmm15() != mine) errors++;
        }
    }
    double pi = sqrt(sum * 6);
    double s = sin(M_PI / 6), c = cos(M_PI / 3);
    bool ok = errors == 0 && fabs(pi - M_PI) < 1e-5 && fabs(s - 0.5) < 1e-9 && fabs(c - 0.5) < 1e-9;
    printf("fpu-test %ld: pi = %.5f, sin 30 = %.3f, hata = %d -> %s\n",
           getpid(), pi, s, errors, ok ? "TAMAM" : "HATALI");
    return ok ? 0 : 1;
}

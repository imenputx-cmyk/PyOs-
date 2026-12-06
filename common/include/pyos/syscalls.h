/* pyos/syscalls.h - Sistem cagrisi numaralari (cekirdek ve programlar ortak kullanir).
 *
 * Kullanici programi cekirdekten bir sey istemek icin:
 *   rax = cagri numarasi, rdi/rsi/rdx/r10/r8/r9 = argumanlar
 *   int 0x80
 *   sonuc rax'ta doner (negatif = hata kodu)
 * 5. asamada bunlarin uzerine POSIX uyumlu bir C kutuphanesi kuracagiz. */
#pragma once

#define SYS_EXIT       0   /* exit(kod)                       */
#define SYS_WRITE      1   /* write(fd, tampon, uzunluk)      */
#define SYS_YIELD      2   /* sirani birak                    */
#define SYS_SLEEP_MS   3   /* sleep_ms(ms)                    */
#define SYS_GETPID     4   /* surec numarasi                  */
#define SYS_UPTIME_MS  5   /* acilistan beri gecen ms         */
#define SYS_CPU_ID     6   /* su an hangi cekirdekte calisiyor */

/* Hata kodlari (POSIX'teki errno degerleriyle ayni) */
#define E_FAULT   14       /* gecersiz bellek adresi */
#define E_BADF     9       /* gecersiz dosya numarasi */
#define E_NOSYS   38       /* boyle bir cagri yok */

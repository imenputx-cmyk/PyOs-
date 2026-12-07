/* random.h - Rastgelelik havuzu (sifreleme anahtarlari icin "tohum").
 *
 * Bilgisayar tahmin edilemeyen sayi uretemez; ama dis olaylarin (kesmelerin:
 * zamanlayici, disk, ag, klavye, fare) tam olarak hangi islemci saat vurusunda
 * geldigi tahmin edilemez. Her kesmede islemcinin zaman sayaci (rdtsc) bir havuza
 * karistirilir. Islemcide donanim rastgele sayi ureteci (RDRAND/RDSEED) varsa o da
 * eklenir. Programlar havuzu SYS_ENTROPY ile okuyup kendi uretecini (ornegin
 * HMAC-DRBG) tohumlar. */
#pragma once
#include <stdint.h>
#include <stddef.h>

void   entropy_init(void);
void   entropy_add(uint64_t value);          /* kesmeden cagrilir: hizli, kilitsiz */
size_t entropy_get(void *out, size_t len);   /* en fazla ENTROPY_MAX bayt */

#define ENTROPY_MAX 256

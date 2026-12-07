/* pyos/time.h - Tarih ve saat donusumleri.
 * Sistem saati "Unix zamani"dir: 1 Ocak 1970 00:00 UTC'den beri gecen saniye. */
#pragma once
#include <stdint.h>

#define TIMEZONE_OFFSET (3 * 3600)      /* Turkiye saati: UTC+3 */

struct civil_time { int year, month, day, hour, minute, second; };

void    unix_to_civil(int64_t t, struct civil_time *out);
int64_t civil_to_unix(const struct civil_time *c);

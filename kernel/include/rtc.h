/* rtc.h - Gercek zaman saati (CMOS). Bilgisayar kapaliyken bile pille calisan saat. */
#pragma once
#include <stdint.h>

void    rtc_init(void);           /* acilista bir kez oku */
int64_t rtc_now(void);            /* Unix zamani (saniye, UTC) */

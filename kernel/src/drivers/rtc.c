/* rtc.c - CMOS saatini acilista bir kez okuruz; sonrasini zamanlayici sayar. */
#include <rtc.h>
#include <stdbool.h>
#include <io.h>
#include <timer.h>
#include <pyos/time.h>

static int64_t boot_time;            /* acilistaki Unix zamani */
static uint64_t boot_ticks;

static uint8_t cmos(uint8_t reg) { outb(0x70, reg); return inb(0x71); }
static int bcd(uint8_t v) { return (v & 0x0F) + (v >> 4) * 10; }

void rtc_init(void) {
    /* Saat guncellenirken okumamak icin "guncelleniyor" bitinin sonmesini bekle;
     * iki okuma ayni cikana kadar tekrar et. */
    uint8_t r[6], prev[6] = { 0xFF };
    for (int tries = 0; tries < 10; tries++) {
        while (cmos(0x0A) & 0x80) { }
        r[0] = cmos(0x00); r[1] = cmos(0x02); r[2] = cmos(0x04);
        r[3] = cmos(0x07); r[4] = cmos(0x08); r[5] = cmos(0x09);
        int same = 1;
        for (int i = 0; i < 6; i++) if (r[i] != prev[i]) same = 0;
        if (same) break;
        for (int i = 0; i < 6; i++) prev[i] = r[i];
    }
    uint8_t status_b = cmos(0x0B);
    bool binary = status_b & 0x04, h24 = status_b & 0x02;
    bool pm = r[2] & 0x80;
    r[2] &= 0x7F;
    struct civil_time c;
    c.second = binary ? r[0] : bcd(r[0]);
    c.minute = binary ? r[1] : bcd(r[1]);
    c.hour   = binary ? r[2] : bcd(r[2]);
    c.day    = binary ? r[3] : bcd(r[3]);
    c.month  = binary ? r[4] : bcd(r[4]);
    c.year   = 2000 + (binary ? r[5] : bcd(r[5]));
    if (!h24) { c.hour %= 12; if (pm) c.hour += 12; }
    boot_time = civil_to_unix(&c);
    boot_ticks = timer_ticks();
}

int64_t rtc_now(void) { return boot_time + (int64_t)((timer_ticks() - boot_ticks) / 1000); }

/* timer.h - PIT zamanlayicisi: saniyede 1000 kez kesme uretir ("tick"). */
#pragma once
#include <stdint.h>

#define TIMER_HZ 1000

void     timer_init(void);
uint64_t timer_ticks(void);          /* acilistan beri gecen milisaniye */
void     timer_sleep_ms(uint64_t ms);

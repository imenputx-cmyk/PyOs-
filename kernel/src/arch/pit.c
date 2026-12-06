#include <timer.h>
#include <interrupts.h>
#include <io.h>
#include <cpu.h>
#include <sched.h>

#define PIT_FREQUENCY 1193182        /* PIT kristalinin sabit frekansi (Hz) */

static volatile uint64_t ticks;

void timer_tick(void) { ticks++; }

static struct regs *on_tick(struct regs *r) {
    timer_tick();
    return r;
}

void timer_init(void) {
    uint16_t divisor = PIT_FREQUENCY / TIMER_HZ;
    outb(0x43, 0x36);                /* kanal 0, kare dalga modu */
    outb(0x40, divisor & 0xFF);
    outb(0x40, divisor >> 8);
    irq_register(0, on_tick);
}

uint64_t timer_ticks(void) { return ticks; }

void timer_sleep_ms(uint64_t ms) {
    /* Zamanlayici calisiyorsa uyurken baska gorevler calissin; yoksa bekle. */
    if (sched_can_sleep()) { thread_sleep_ms(ms); return; }
    uint64_t end = ticks + ms * TIMER_HZ / 1000;
    while (ticks < end) cpu_wait();
}

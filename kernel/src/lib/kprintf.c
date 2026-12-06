#include <kprintf.h>
#include <stdint.h>
#include <stdbool.h>
#include <spinlock.h>
#include <console.h>
#include <serial.h>
#include <string.h>
#include <format.h>

/* ---- Ekrana ve seri porta yazma ---- */
static spinlock_t print_lock = SPINLOCK_INIT;

static void emit(const char *s) {
    serial_write(s);
    console_write(s);
}

void kvprintf(const char *fmt, va_list ap) {
    char buf[512];
    vsnprintf(buf, sizeof buf, fmt, ap);
    spin_lock_irqsave(&print_lock);
    emit(buf);
    spin_unlock_irqrestore(&print_lock);
}

void kprintf(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    kvprintf(fmt, ap);
    va_end(ap);
}

void klog(enum log_level level, const char *fmt, ...) {
    static const char *tags[] = { " BİLGİ ", " TAMAM ", " UYARI ", " HATA  " };
    static const uint32_t colors[] = { CONSOLE_MUTED, CONSOLE_GREEN, CONSOLE_YELLOW, CONSOLE_RED };
    char buf[512];
    va_list ap; va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);

    spin_lock_irqsave(&print_lock);
    uint32_t old = console_get_color();
    emit("[");
    console_set_color(colors[level]);
    emit(tags[level]);
    console_set_color(old);
    emit("] ");
    emit(buf);
    emit("\n");
    spin_unlock_irqrestore(&print_lock);
}

void kwrite(const char *buf, size_t len) {
    spin_lock_irqsave(&print_lock);
    for (size_t i = 0; i < len; i++) serial_putc(buf[i]);
    console_write_n(buf, len);
    spin_unlock_irqrestore(&print_lock);
}

void kprintf_force_unlock(void) {
    print_lock.locked = 0;
}

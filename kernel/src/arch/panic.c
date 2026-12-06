#include <panic.h>
#include <interrupts.h>
#include <console.h>
#include <kprintf.h>
#include <cpu.h>
#include <io.h>
#include <fb.h>
#include <apic.h>
#include <smp.h>
#include <sched.h>

#define PANIC_BG RGB(0x2a, 0x12, 0x16)

static struct regs *on_halt(struct regs *r) { (void)r; halt_forever(); }

void panic_init(void) { interrupt_register(VEC_HALT, on_halt); }

static void panic_screen(const char *title) {
    interrupts_disable();
    if (apic_active()) lapic_send_ipi_all_others(VEC_HALT);   /* diger cekirdekleri durdur */
    kprintf_force_unlock();
    console_force_unlock();
    fb_fill_rect(0, 0, fb_width(), fb_height(), PANIC_BG);
    fb_fill_rect(0, 0, fb_width(), 4, CONSOLE_RED);
    fb_draw_text(48, 40, "PyOs ++ durdu", CONSOLE_TEXT, 2);
    fb_draw_text(48, 80, title, CONSOLE_RED, 1);
    console_set_cursor_visible(false);
    console_init(48, 120, fb_width() - 96, fb_height() - 160, PANIC_BG);
    console_set_color(CONSOLE_TEXT);
    kprintf("\n*** PANIK: %s ***\n", title);
    if (apic_active()) {
        struct thread *t = this_cpu()->current;
        kprintf("Çekirdek %u, görev: %s\n", this_cpu()->id, t ? t->name : "(yok)");
    }
}

__attribute__((noreturn)) static void stop(void) {
    console_set_color(CONSOLE_MUTED);
    kprintf("\nSistem durduruldu. Bilgisayarı yeniden başlatabilirsiniz.\n");
    halt_forever();
}

void panic(const char *fmt, ...) {
    char msg[256];
    va_list ap; va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    panic_screen(msg);
    stop();
}

void panic_exception(struct regs *r) {
    char title[128];
    snprintf(title, sizeof title, "İşlemci istisnası #%lu: %s", r->vector, exception_name(r->vector));
    panic_screen(title);

    if (r->vector == 14) {             /* sayfa hatasi: neden oldugunu acikla */
        uint64_t e = r->error_code;
        kprintf("Erişilen adres : %p\n", (void *)read_cr2());
        kprintf("Sebep          : %s, %s, %s%s\n",
                (e & 1) ? "izin ihlali" : "sayfa eşlenmemiş",
                (e & 2) ? "yazma" : "okuma",
                (e & 4) ? "kullanıcı modu" : "çekirdek modu",
                (e & 16) ? ", komut çalıştırma" : "");
    } else if (r->error_code) {
        kprintf("Hata kodu      : 0x%lx\n", r->error_code);
    }

    console_set_color(CONSOLE_MUTED);
    kprintf("\nYazmaçlar:\n");
    console_set_color(CONSOLE_TEXT);
    kprintf("RIP=%016lx  RSP=%016lx  RFLAGS=%016lx\n", r->rip, r->rsp, r->rflags);
    kprintf("RAX=%016lx  RBX=%016lx  RCX=%016lx\n", r->rax, r->rbx, r->rcx);
    kprintf("RDX=%016lx  RSI=%016lx  RDI=%016lx\n", r->rdx, r->rsi, r->rdi);
    kprintf("RBP=%016lx  R8 =%016lx  R9 =%016lx\n", r->rbp, r->r8, r->r9);
    kprintf("R10=%016lx  R11=%016lx  R12=%016lx\n", r->r10, r->r11, r->r12);
    kprintf("R13=%016lx  R14=%016lx  R15=%016lx\n", r->r13, r->r14, r->r15);
    kprintf("CS=%04lx  SS=%04lx  CR3=%016lx\n", r->cs, r->ss, read_cr3());
    stop();
}

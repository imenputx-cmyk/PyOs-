#include <random.h>
#include <interrupts.h>
#include <gdt.h>
#include <pic.h>
#include <panic.h>
#include <apic.h>
#include <smp.h>
#include <sched.h>
#include <process.h>

struct idt_entry {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t  ist;
    uint8_t  type_attr;
    uint16_t offset_mid;
    uint32_t offset_high;
    uint32_t zero;
} __attribute__((packed));

struct idtr { uint16_t limit; uint64_t base; } __attribute__((packed));

static struct idt_entry    idt[256];
static interrupt_handler_t handlers[256];
extern uint64_t            isr_stub_table[256];

static void set_gate(uint8_t v, uint64_t handler, uint8_t ist, uint8_t dpl) {
    idt[v] = (struct idt_entry){
        .offset_low  = handler & 0xFFFF,
        .selector    = GDT_KERNEL_CODE,
        .ist         = ist,
        .type_attr   = 0x8E | (dpl << 5),   /* mevcut, kesme kapisi */
        .offset_mid  = (handler >> 16) & 0xFFFF,
        .offset_high = handler >> 32,
    };
}

void idt_init(void) {
    for (int v = 0; v < 256; v++)
        set_gate(v, isr_stub_table[v], v == 8 ? 1 : 0, 0);  /* cift hata ayri yiginda */
    set_gate(VEC_SYSCALL, isr_stub_table[VEC_SYSCALL], 0, 3);  /* kullanici programi cagirabilir */
    idt_load();
}

void idt_load(void) {
    struct idtr idtr = { sizeof idt - 1, (uint64_t)idt };
    __asm__ volatile ("lidt %0" : : "m"(idtr));
}

void interrupt_register(uint8_t vector, interrupt_handler_t handler) {
    handlers[vector] = handler;
}

void irq_register(uint8_t irq, interrupt_handler_t handler) {
    interrupt_register(IRQ_BASE + irq, handler);
    if (apic_active()) ioapic_route_irq(irq, IRQ_BASE + irq, cpu_get(0)->lapic_id);
    else pic_unmask(irq);
}

static const char *const names[32] = {
    "Sıfıra bölme", "Hata ayıklama", "Maskelenemez kesme (NMI)", "Kesme noktası",
    "Taşma", "Sınır aşımı", "Geçersiz komut", "Aygıt yok (FPU)",
    "Çift hata", "Yardımcı işlemci taşması", "Geçersiz TSS", "Segment yok",
    "Yığın segment hatası", "Genel koruma hatası", "Sayfa hatası", "Ayrılmış",
    "x87 kayan nokta hatası", "Hizalama denetimi", "Makine denetimi", "SIMD kayan nokta hatası",
    "Sanallaştırma hatası", "Kontrol koruma hatası", "Ayrılmış", "Ayrılmış",
    "Ayrılmış", "Ayrılmış", "Ayrılmış", "Ayrılmış",
    "Hipervizör enjeksiyonu", "VMM iletişim hatası", "Güvenlik hatası", "Ayrılmış",
};

const char *exception_name(uint64_t v) {
    return v < 32 ? names[v] : "Bilinmeyen kesme";
}

/* interrupts.asm, gorev degisiminden sonra (yeni gorevin yiginindayken) bunu cagirir. */
void isr_after_switch(void) {
    sched_after_switch();
}

static struct regs *dispatch(struct regs *r);

/* interrupts.asm her kesmede buraya gelir. */
struct regs *isr_dispatch(struct regs *r) {
    /* Durdurulan surec (Ctrl+C) yeni sistem cagrisi yapamaz: hemen kapat. */
    if (r->vector == VEC_SYSCALL && thread_killed()) {
        interrupts_disable();
        return sched_exit_current(r);
    }
    r = dispatch(r);
    /* Kullanici moduna donecek gorevin sureci durdurulduysa donmesin: kapat.
     * Bu kesmede zaten gorev degistiyse (prev dolu) ikinci kez degistiremeyiz:
     * prev'in kaydi kaybolur. O zaman gorev bir sonraki kesmede (en gec 1 ms) kapanir. */
    if ((r->cs & 3) && !this_cpu()->prev && thread_killed()) {
        interrupts_disable();
        r = sched_exit_current(r);
    }
    return r;
}

static struct regs *dispatch(struct regs *r) {
    uint64_t v = r->vector;

    /* Once "kesmeyi aldim" (EOI) de: isleyici gorev degistirse bile denetleyici takilmasin. */
    if (v >= IRQ_BASE && v < IRQ_BASE + 16 && !apic_active()) {
        uint8_t irq = v - IRQ_BASE;
        if (pic_is_spurious(irq)) return r;
        pic_eoi(irq);
    } else if (v >= 32 && v != VEC_SYSCALL && v != VEC_YIELD && v != VEC_SPURIOUS) {
        lapic_eoi();
    }
    if (v >= 32 && v != VEC_SYSCALL && v != VEC_YIELD) entropy_add(v);   /* kesme zamani: rastgelelik */

    if (handlers[v]) return handlers[v](r);
    if (v < 32) {
        if (r->cs & 3) return process_fault(r);   /* kullanici programi hata yapti: sadece onu kapat */
        panic_exception(r);
    }
    return r;
}

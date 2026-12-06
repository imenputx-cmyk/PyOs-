#include <apic.h>
#include <acpi.h>
#include <vmm.h>
#include <cpu.h>
#include <timer.h>
#include <interrupts.h>
#include <pic.h>

/* LAPIC yazmaclari (bellekte esli G/C) */
#define LAPIC_ID          0x020
#define LAPIC_TPR         0x080
#define LAPIC_EOI         0x0B0
#define LAPIC_SVR         0x0F0
#define LAPIC_ICR_LOW     0x300
#define LAPIC_ICR_HIGH    0x310
#define LAPIC_LVT_TIMER   0x320
#define LAPIC_TIMER_INIT  0x380
#define LAPIC_TIMER_CUR   0x390
#define LAPIC_TIMER_DIV   0x3E0

#define IA32_APIC_BASE_MSR 0x1B

static volatile uint8_t *lapic;
static uint32_t          ticks_per_period;    /* 1 ms'de kac LAPIC sayaci */
static bool              active;

static inline uint32_t lapic_read(uint32_t reg)          { return *(volatile uint32_t *)(lapic + reg); }
static inline void     lapic_write(uint32_t reg, uint32_t v) { *(volatile uint32_t *)(lapic + reg) = v; }

void lapic_init(void) {
    uint64_t base = rdmsr(IA32_APIC_BASE_MSR);
    wrmsr(IA32_APIC_BASE_MSR, base | (1 << 11));          /* APIC'i ac */
    if (!lapic) lapic = vmm_map_mmio(base & 0xFFFFF000, 0x1000);

    lapic_write(LAPIC_TPR, 0);                             /* tum kesmeleri kabul et */
    lapic_write(LAPIC_SVR, 0x100 | VEC_SPURIOUS);          /* yazilim acma biti + sahte kesme vektoru */
}

void lapic_eoi(void) { lapic_write(LAPIC_EOI, 0); }

uint32_t lapic_id(void) { return lapic_read(LAPIC_ID) >> 24; }

void lapic_timer_calibrate(void) {
    /* LAPIC zamanlayicisinin hizi islemciden islemciye degisir. PIT'in bildigimiz
     * hizini kullanarak 50 ms'de kac kez saydigini olceriz. */
    lapic_write(LAPIC_TIMER_DIV, 0x3);                     /* 16'ya bol */
    lapic_write(LAPIC_LVT_TIMER, 1 << 16);                 /* maskeli: kesme uretme */
    lapic_write(LAPIC_TIMER_INIT, 0xFFFFFFFF);
    timer_sleep_ms(50);
    uint32_t elapsed = 0xFFFFFFFF - lapic_read(LAPIC_TIMER_CUR);
    lapic_write(LAPIC_TIMER_INIT, 0);
    ticks_per_period = elapsed / 50 * (1000 / TIMER_HZ);
}

void lapic_timer_start(void) {
    lapic_write(LAPIC_TIMER_DIV, 0x3);
    lapic_write(LAPIC_LVT_TIMER, VEC_TIMER | (1 << 17));   /* periyodik mod */
    lapic_write(LAPIC_TIMER_INIT, ticks_per_period);
}

void lapic_send_ipi_all_others(uint8_t vector) {
    if (!lapic) return;
    lapic_write(LAPIC_ICR_HIGH, 0);
    lapic_write(LAPIC_ICR_LOW, vector | (3 << 18));        /* "kendim haric herkese" */
    while (lapic_read(LAPIC_ICR_LOW) & (1 << 12)) cpu_pause();
}

void lapic_send_ipi(uint32_t dest, uint8_t vector) {
    uint64_t f = irq_save();                 /* ICR iki yazmac: arada kesilmemeli */
    while (lapic_read(LAPIC_ICR_LOW) & (1 << 12)) cpu_pause();
    lapic_write(LAPIC_ICR_HIGH, dest << 24);
    lapic_write(LAPIC_ICR_LOW, vector);
    irq_restore(f);
}

/* ---- IOAPIC ---- */
static volatile uint32_t *ioapic_regs[MAX_IOAPICS];

static void ioapic_write(int i, uint32_t reg, uint32_t v) {
    ioapic_regs[i][0] = reg;          /* IOREGSEL: hangi yazmac */
    ioapic_regs[i][4] = v;            /* IOWIN (0x10 ofset): deger */
}
static uint32_t ioapic_read(int i, uint32_t reg) {
    ioapic_regs[i][0] = reg;
    return ioapic_regs[i][4];
}

void ioapic_init(void) {
    for (uint32_t i = 0; i < acpi_ioapic_count; i++) {
        ioapic_regs[i] = vmm_map_mmio(acpi_ioapics[i].phys, 0x1000);
        uint32_t count = ((ioapic_read(i, 1) >> 16) & 0xFF) + 1;
        for (uint32_t n = 0; n < count; n++)              /* her hatti kapat */
            ioapic_write(i, 0x10 + n * 2, 1 << 16);
    }
    /* Artik eski PIC'e ihtiyac yok: tamamen sustur. */
    for (uint8_t irq = 0; irq < 16; irq++) pic_mask(irq);
    active = true;
}

void ioapic_route_irq(uint8_t isa_irq, uint8_t vector, uint32_t dest) {
    struct irq_override o = acpi_isa_irqs[isa_irq];
    for (uint32_t i = 0; i < acpi_ioapic_count; i++) {
        uint32_t count = ((ioapic_read(i, 1) >> 16) & 0xFF) + 1;
        if (o.gsi < acpi_ioapics[i].gsi_base || o.gsi >= acpi_ioapics[i].gsi_base + count) continue;
        uint32_t pin = o.gsi - acpi_ioapics[i].gsi_base;
        uint32_t low = vector;
        if ((o.flags & 3) == 3)        low |= 1 << 13;    /* aktif dusuk */
        if (((o.flags >> 2) & 3) == 3) low |= 1 << 15;    /* seviye tetiklemeli */
        ioapic_write(i, 0x10 + pin * 2 + 1, dest << 24);
        ioapic_write(i, 0x10 + pin * 2, low);
        return;
    }
}

bool apic_active(void) { return active; }

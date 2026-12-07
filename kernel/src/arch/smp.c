#include <smp.h>
#include <limine.h>
#include <gdt.h>
#include <interrupts.h>
#include <apic.h>
#include <vmm.h>
#include <pmm.h>
#include <mm.h>
#include <sched.h>
#include <timer.h>
#include <cpu.h>
#include <panic.h>
#include <kprintf.h>

#define IA32_GS_BASE        0xC0000101
#define IA32_KERNEL_GS_BASE 0xC0000102

static struct cpu cpus[MAX_CPUS];
static uint32_t   count = 1;
static uint8_t    bsp_df_stack[16384] __attribute__((aligned(16)));

static void set_this_cpu(struct cpu *c) {
    c->self = c;
    wrmsr(IA32_GS_BASE, (uint64_t)c);       /* cekirdek modunda GS = bu cekirdek */
    wrmsr(IA32_KERNEL_GS_BASE, 0);          /* kullanici modunun GS'si (swapgs ile yer degistirir) */
}

void smp_init_bsp(uint32_t bsp_lapic_id) {
    struct cpu *c = &cpus[0];
    c->id = 0;
    c->lapic_id = bsp_lapic_id;
    set_this_cpu(c);
    gdt_init(c, (uint64_t)bsp_df_stack + sizeof bsp_df_stack);
    fpu_cpu_init();
    c->online = true;
}

/* Diger cekirdekler (AP) Limine tarafindan buraya gonderilir. */
static void ap_entry(struct limine_smp_info *info) {
    struct cpu *c = (struct cpu *)info->extra_argument;
    vmm_load_kernel_space();                 /* NX'i ac, bizim sayfa tablolarimiza gec */
    set_this_cpu(c);

    uint64_t df = pmm_alloc_pages(4);
    if (!df) panic("Çekirdek %u için yığın ayrılamadı", c->id);
    gdt_init(c, (uint64_t)phys_to_virt(df) + 4 * PAGE_SIZE);
    idt_load();
    fpu_cpu_init();
    lapic_init();

    __atomic_store_n(&c->online, true, __ATOMIC_RELEASE);
    sched_start_cpu();                       /* bu cekirdek artik gorev calistirabilir */
}

void smp_start_aps(struct limine_smp_response *smp) {
    for (uint64_t i = 0; i < smp->cpu_count; i++) {
        struct limine_smp_info *info = smp->cpus[i];
        if (info->lapic_id == smp->bsp_lapic_id) continue;
        if (count >= MAX_CPUS) break;

        struct cpu *c = &cpus[count];
        c->id = count++;
        c->lapic_id = info->lapic_id;
        info->extra_argument = (uint64_t)c;
        /* goto_address'e yazmak, o cekirdegi uyandirir. */
        __atomic_store_n(&info->goto_address, ap_entry, __ATOMIC_SEQ_CST);
    }

    /* Hepsinin hazir olmasini bekle (en fazla 1 saniye). */
    uint64_t deadline = timer_ticks() + 1000;
    for (uint32_t i = 1; i < count; i++) {
        while (!__atomic_load_n(&cpus[i].online, __ATOMIC_ACQUIRE) && timer_ticks() < deadline)
            cpu_pause();
        if (!cpus[i].online) klog(LOG_WARN, "Çekirdek %u yanıt vermedi", i);
    }
}

uint32_t cpu_count(void) { return count; }
struct cpu *cpu_get(uint32_t id) { return id < count ? &cpus[id] : NULL; }

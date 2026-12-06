#include <gdt.h>
#include <smp.h>
#include <string.h>

struct gdtr { uint16_t limit; uint64_t base; } __attribute__((packed));

void gdt_init(struct cpu *cpu, uint64_t df_stack_top) {
    uint64_t *gdt = cpu->gdt;
    struct tss *tss = &cpu->tss;

    gdt[0] = 0;                        /* zorunlu bos giris          */
    gdt[1] = 0x00AF9A000000FFFFull;    /* cekirdek kodu  (64-bit)    */
    gdt[2] = 0x00CF92000000FFFFull;    /* cekirdek verisi            */
    gdt[3] = 0x00CFF2000000FFFFull;    /* kullanici verisi (halka 3) */
    gdt[4] = 0x00AFFA000000FFFFull;    /* kullanici kodu   (halka 3) */

    memset(tss, 0, sizeof *tss);
    tss->ist[0]     = df_stack_top;
    tss->iomap_base = sizeof *tss;

    /* TSS tanimi 16 bayt (iki giris) kaplar. */
    uint64_t base = (uint64_t)tss, limit = sizeof *tss - 1;
    gdt[5] = (limit & 0xFFFF) | ((base & 0xFFFFFF) << 16) | (0x89ull << 40)
           | (((limit >> 16) & 0xF) << 48) | (((base >> 24) & 0xFF) << 56);
    gdt[6] = base >> 32;

    struct gdtr gdtr = { sizeof(uint64_t) * GDT_ENTRIES - 1, (uint64_t)gdt };
    __asm__ volatile (
        "lgdt %0\n"
        /* CS yazmaci dogrudan degistirilemez: "uzak donus" (lretq) ile yukleriz. */
        "pushq %1\n"
        "leaq 1f(%%rip), %%rax\n"
        "pushq %%rax\n"
        "lretq\n"
        "1:\n"
        "movw %w2, %%ax\n"
        "movw %%ax, %%ds\n"
        "movw %%ax, %%es\n"
        "movw %%ax, %%ss\n"
        "ltr %w3\n"
        : : "m"(gdtr), "i"(GDT_KERNEL_CODE), "i"(GDT_KERNEL_DATA), "r"((uint16_t)GDT_TSS)
        : "rax", "memory");
    /* Not: FS/GS'ye dokunmuyoruz; GS'nin taban adresi "bu cekirdek" bilgisini tutar. */
}

void tss_set_kernel_stack(uint64_t rsp0) {
    this_cpu()->tss.rsp[0] = rsp0;
}

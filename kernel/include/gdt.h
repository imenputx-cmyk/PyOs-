/* gdt.h - Global Descriptor Table ve TSS.
 * 64-bit modda bellek "segment"leri neredeyse kullanilmaz, ama islemci yine de
 * cekirdek (halka 0) ve kullanici (halka 3) kod/veri tanimlarini GDT'de ister.
 * TSS ise kesme gelince hangi yigina (stack) gecilecegini soyler.
 * Her islemci cekirdeginin kendi GDT'si ve TSS'i vardir. */
#pragma once
#include <stdint.h>

#define GDT_KERNEL_CODE 0x08
#define GDT_KERNEL_DATA 0x10
#define GDT_USER_DATA   (0x18 | 3)
#define GDT_USER_CODE   (0x20 | 3)
#define GDT_TSS         0x28
#define GDT_ENTRIES     7

struct tss {
    uint32_t reserved0;
    uint64_t rsp[3];       /* halka 0-2'ye gecerken kullanilacak yiginlar */
    uint64_t reserved1;
    uint64_t ist[7];       /* "acil durum" yiginlari (orn. cift hata icin) */
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iomap_base;
} __attribute__((packed));

struct cpu;

/* Bu cekirdegin GDT ve TSS'ini kurup yukler. */
void gdt_init(struct cpu *cpu, uint64_t double_fault_stack_top);
/* Kullanici modundan cekirdege girerken kullanilacak yigini ayarla. */
void tss_set_kernel_stack(uint64_t rsp0);

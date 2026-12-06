/* gdt.h - Global Descriptor Table.
 * 64-bit modda bellek "segment"leri neredeyse kullanilmaz, ama islemci yine de
 * cekirdek (halka 0) ve kullanici (halka 3) kod/veri tanimlarini GDT'de ister.
 * TSS ise kesme gelince hangi yigina (stack) gecilecegini soyler. */
#pragma once
#include <stdint.h>

#define GDT_KERNEL_CODE 0x08
#define GDT_KERNEL_DATA 0x10
#define GDT_USER_DATA   (0x18 | 3)
#define GDT_USER_CODE   (0x20 | 3)
#define GDT_TSS         0x28

void gdt_init(void);
/* Kullanici modundan cekirdege girerken kullanilacak yigini ayarla. */
void tss_set_kernel_stack(uint64_t rsp0);

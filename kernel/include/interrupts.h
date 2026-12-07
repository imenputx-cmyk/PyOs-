/* interrupts.h - Kesmeler ve istisnalar.
 * Kesme: bir aygitin (klavye, zamanlayici...) islemciye "bana bak" demesi.
 * Istisna: islemcinin bir hata bulmasi (sifira bolme, gecersiz bellek...).
 * Ikisinde de islemci o anki isi birakip IDT'de kayitli fonksiyonu calistirir. */
#pragma once
#include <stdint.h>

/* Kesme aninda kaydedilen yazmaclar (interrupts.asm'deki siraya uygun). */
struct regs {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t vector, error_code;
    uint64_t rip, cs, rflags, rsp, ss;       /* islemcinin kendi kaydettikleri */
};

/* Isleyici yazmaclari degistirip baska bir yere donebilir (gorev degisimi icin). */
typedef struct regs *(*interrupt_handler_t)(struct regs *r);

/* Kesme vektorleri */
#define IRQ_BASE     32       /* eski ISA donanim kesmeleri: 32 + IRQ numarasi */
#define VEC_TIMER    0x40     /* her cekirdegin LAPIC zamanlayicisi */
#define VEC_MSI_BASE 0x50     /* 0x50-0x5F: aygitlarin MSI kesmeleri */
#define VEC_SYSCALL  0x80     /* kullanici programlarinin sistem cagrisi (int 0x80) */
#define VEC_YIELD    0x81     /* cekirdek icinden "sirami birakiyorum" */
#define VEC_RESCHED  0x82     /* IPI: "bos cekirdek, uyan: hazir gorev var" */
#define VEC_HALT     0xFE     /* panik: diger cekirdekleri durdur */
#define VEC_SPURIOUS 0xFF     /* LAPIC'in "sahte" kesmesi */

void idt_init(void);
void idt_load(void);          /* diger cekirdekler icin: hazir tabloyu yukle */
void interrupt_register(uint8_t vector, interrupt_handler_t handler);
void irq_register(uint8_t irq, interrupt_handler_t handler);   /* PIC hattini da acar */
const char *exception_name(uint64_t vector);

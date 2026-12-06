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

#define IRQ_BASE 32           /* donanim kesmeleri 32. vektorden baslar */

void idt_init(void);
void interrupt_register(uint8_t vector, interrupt_handler_t handler);
void irq_register(uint8_t irq, interrupt_handler_t handler);   /* PIC hattini da acar */
const char *exception_name(uint64_t vector);

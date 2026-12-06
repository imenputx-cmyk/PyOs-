/* pic.h - 8259 PIC (Programlanabilir Kesme Denetleyicisi).
 * Eski ama her PC'de (ve QEMU'da) bulunan kesme denetleyicisi. 3. asamada
 * cok cekirdek destegi icin yerini modern APIC'e birakacak. */
#pragma once
#include <stdint.h>
#include <stdbool.h>

void pic_init(void);
void pic_unmask(uint8_t irq);
void pic_mask(uint8_t irq);
void pic_eoi(uint8_t irq);
bool pic_is_spurious(uint8_t irq);

/* apic.h - APIC kesme denetleyicileri.
 *
 * LAPIC  : Her islemci cekirdeginin icinde bir tane. Cekirdegin kendi
 *          zamanlayicisi vardir; cekirdekler birbirine kesme (IPI) gonderebilir.
 * IOAPIC : Aygitlardan (klavye, disk...) gelen kesmeleri istenen cekirdege yonlendirir.
 * Eski 8259 PIC tek cekirdek icindi; cok cekirdekte APIC zorunlu. */
#pragma once
#include <stdint.h>
#include <stdbool.h>

void     lapic_init(void);                      /* her cekirdekte bir kez */
void     lapic_eoi(void);                       /* "kesmeyi isledim" */
uint32_t lapic_id(void);
void     lapic_timer_calibrate(void);           /* PIT ile olcer (sadece BSP) */
void     lapic_timer_start(void);               /* periyodik, TIMER_HZ */
void     lapic_send_ipi_all_others(uint8_t vector);
void     lapic_send_ipi(uint32_t dest_lapic_id, uint8_t vector);

void     ioapic_init(void);
void     ioapic_route_irq(uint8_t isa_irq, uint8_t vector, uint32_t dest_lapic_id);

bool     apic_active(void);

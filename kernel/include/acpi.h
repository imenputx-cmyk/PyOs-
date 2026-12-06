/* acpi.h - ACPI tablolarini okuma.
 * ACPI, firmware'in (BIOS/UEFI) isletim sistemine donanimi anlattigi
 * tablolardir. Biz simdilik sadece MADT'yi okuyoruz: hangi kesme
 * denetleyicileri var ve eski ISA kesmeleri nereye bagli. */
#pragma once
#include <stdint.h>

#define MAX_IOAPICS 8

struct ioapic_info { uint8_t id; uint64_t phys; uint32_t gsi_base; };

struct irq_override {        /* "ISA IRQ x aslinda GSI y'ye bagli" bilgisi */
    uint32_t gsi;
    uint16_t flags;          /* kutup (polarity) ve tetikleme (trigger) bicimi */
};

extern struct ioapic_info  acpi_ioapics[MAX_IOAPICS];
extern uint32_t            acpi_ioapic_count;
extern struct irq_override acpi_isa_irqs[16];

void acpi_init(uint64_t rsdp_address);

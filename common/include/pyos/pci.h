/* pyos/pci.h - PCI aygit bilgisi (cekirdek ve suruculer ortak kullanir). */
#pragma once
#include <stdint.h>

#define PCI_BAR_COUNT 6

struct pci_info {
    uint8_t  bus, dev, fn;
    uint8_t  class_code, subclass, prog_if;
    uint16_t vendor, device;
    uint8_t  irq_line, has_msi;
    uint64_t bar[PCI_BAR_COUNT];        /* fiziksel adres (G/C ise port numarasi) */
    uint64_t bar_size[PCI_BAR_COUNT];   /* 0: kullanilmiyor */
    uint8_t  bar_io[PCI_BAR_COUNT];     /* 1: G/C portu, 0: bellek (MMIO) */
};

/* Sik kullanilan siniflar */
#define PCI_CLASS_STORAGE   0x01
#define PCI_SUB_SATA        0x06
#define PCI_PROGIF_AHCI     0x01
#define PCI_SUB_NVM         0x08
#define PCI_CLASS_NETWORK   0x02
#define PCI_SUB_ETHERNET    0x00
#define PCI_PROGIF_NVME     0x02
#define PCI_CLASS_MULTIMEDIA 0x04
#define PCI_SUB_HDA         0x03
#define PCI_CLASS_SERIAL    0x0C
#define PCI_SUB_USB         0x03
#define PCI_PROGIF_XHCI     0x30

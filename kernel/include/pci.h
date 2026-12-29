/* pci.h - PCI veri yolu: bilgisayardaki aygitlari (disk denetleyici, ag karti,
 * ses karti...) bulma ve ayarlama.
 *
 * Her PCI aygitinin 256 baytlik bir "ayar alani" vardir: kim oldugu (uretici,
 * aygit numarasi, sinifi) ve yazmaclarinin bellekteki yeri (BAR) burada yazar. */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <pyos/pci.h>

struct pci_device {
    struct pci_info info;            /* programlara da verilen ozet bilgi */
    int             msi_slot;        /* ayrilmis MSI kesme yuvasi (-1: yok) */
    volatile uint32_t *msix_table;   /* MSI-X tablosu (eslenmisse) */
};

void               pci_init(void);
size_t             pci_count(void);
struct pci_device *pci_get(size_t i);
/* Sinifi tutan aygitlari sirayla bulmak icin: *index'ten aramaya baslar */
struct pci_device *pci_find_class(uint8_t cls, uint8_t sub, uint8_t prog_if, size_t *index);

uint32_t pci_read(struct pci_device *d, uint8_t off, uint8_t width);
void     pci_write(struct pci_device *d, uint8_t off, uint8_t width, uint32_t value);

/* MSI: aygit kesmesini dogrudan bir islemci cekirdegine "mesaj" olarak gondersin.
 * Eski kesme hatlarindan (INTx) daha basit ve paylasilmaz. 0 ya da -hata. */
int      pci_enable_msi(struct pci_device *d, uint8_t vector, uint32_t lapic_id);
/* MSI-X: MSI'in gelismis hali (NVMe, ag kartlari). Tablodaki ilk girdi kullanilir. */
int      pci_enable_msix(struct pci_device *d, uint8_t vector, uint32_t lapic_id);
bool     pci_has_msi(struct pci_device *d);      /* klasik MSI var mi */

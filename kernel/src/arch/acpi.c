#include <acpi.h>
#include <stdbool.h>
#include <mm.h>
#include <string.h>
#include <panic.h>
#include <kprintf.h>

struct rsdp {
    char     signature[8];      /* "RSD PTR " */
    uint8_t  checksum;
    char     oem_id[6];
    uint8_t  revision;          /* 0: ACPI 1.0 (RSDT), 2+: XSDT de var */
    uint32_t rsdt_address;
    uint32_t length;
    uint64_t xsdt_address;
    uint8_t  ext_checksum;
    uint8_t  reserved[3];
} __attribute__((packed));

struct sdt_header {
    char     signature[4];
    uint32_t length;
    uint8_t  revision, checksum;
    char     oem_id[6], oem_table_id[8];
    uint32_t oem_revision, creator_id, creator_revision;
} __attribute__((packed));

struct madt {
    struct sdt_header h;
    uint32_t lapic_address;
    uint32_t flags;
    uint8_t  entries[];
} __attribute__((packed));

struct ioapic_info  acpi_ioapics[MAX_IOAPICS];
uint32_t            acpi_ioapic_count;
struct irq_override acpi_isa_irqs[16];

static struct sdt_header *find_table(struct rsdp *rsdp, const char *sig) {
    bool xsdt = rsdp->revision >= 2 && rsdp->xsdt_address;
    struct sdt_header *root = phys_to_virt(xsdt ? rsdp->xsdt_address : rsdp->rsdt_address);
    size_t entry_size = xsdt ? 8 : 4;
    size_t count = (root->length - sizeof *root) / entry_size;
    uint8_t *entries = (uint8_t *)(root + 1);

    for (size_t i = 0; i < count; i++) {
        uint64_t addr = 0;
        memcpy(&addr, entries + i * entry_size, entry_size);
        struct sdt_header *t = phys_to_virt(addr);
        if (memcmp(t->signature, sig, 4) == 0) return t;
    }
    return NULL;
}

void acpi_init(uint64_t rsdp_address) {
    /* Varsayilan: ISA IRQ n = GSI n, kenar tetiklemeli, aktif yuksek */
    for (int i = 0; i < 16; i++) acpi_isa_irqs[i] = (struct irq_override){ (uint32_t)i, 0 };

    if (rsdp_address >= hhdm_offset) rsdp_address -= hhdm_offset;   /* fiziksel adres istiyoruz */
    struct rsdp *rsdp = phys_to_virt(rsdp_address);
    if (memcmp(rsdp->signature, "RSD PTR ", 8) != 0) panic("ACPI: RSDP imzası bozuk");

    struct madt *madt = (struct madt *)find_table(rsdp, "APIC");
    if (!madt) panic("ACPI: MADT tablosu bulunamadı (APIC yok mu?)");

    uint8_t *p = madt->entries, *end = (uint8_t *)madt + madt->h.length;
    while (p + 2 <= end && p[1] >= 2) {
        uint8_t type = p[0], len = p[1];
        if (type == 1 && acpi_ioapic_count < MAX_IOAPICS) {          /* IOAPIC */
            uint32_t addr, gsi;
            memcpy(&addr, p + 4, 4); memcpy(&gsi, p + 8, 4);
            acpi_ioapics[acpi_ioapic_count++] = (struct ioapic_info){ p[2], addr, gsi };
        } else if (type == 2) {                                       /* kesme yonlendirmesi */
            uint8_t source = p[3]; uint32_t gsi; uint16_t flags;
            memcpy(&gsi, p + 4, 4); memcpy(&flags, p + 8, 2);
            if (source < 16) acpi_isa_irqs[source] = (struct irq_override){ gsi, flags };
        }
        p += len;
    }
    if (!acpi_ioapic_count) panic("ACPI: IOAPIC bulunamadı");
}

/* pci.c - PCI aygitlarini tarama.
 *
 * Ayar alanina eski yontemle (G/C portlari 0xCF8 ve 0xCFC) erisiyoruz: once
 * 0xCF8'e "hangi aygitin hangi yazmaci" yazilir, sonra 0xCFC'den okunur/yazilir.
 * Hem QEMU'da hem gercek bilgisayarlarda calisir. */
#include <pci.h>
#include <io.h>
#include <spinlock.h>
#include <kprintf.h>
#include <string.h>
#include <vmm.h>

#define CONFIG_ADDRESS 0xCF8
#define CONFIG_DATA    0xCFC
#define MAX_DEVICES    64

static struct pci_device devices[MAX_DEVICES];
static size_t            device_count;
static spinlock_t        cfg_lock = SPINLOCK_INIT;

static inline void outl(uint16_t port, uint32_t v) { __asm__ volatile ("outl %0, %1" : : "a"(v), "Nd"(port)); }
static inline uint32_t inl(uint16_t port) { uint32_t v; __asm__ volatile ("inl %1, %0" : "=a"(v) : "Nd"(port)); return v; }

static uint32_t cfg_read32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off) {
    spin_lock_irqsave(&cfg_lock);
    outl(CONFIG_ADDRESS, 0x80000000u | (uint32_t)bus << 16 | (uint32_t)dev << 11 | (uint32_t)fn << 8 | (off & 0xFC));
    uint32_t v = inl(CONFIG_DATA);
    spin_unlock_irqrestore(&cfg_lock);
    return v;
}

static void cfg_write32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off, uint32_t v) {
    spin_lock_irqsave(&cfg_lock);
    outl(CONFIG_ADDRESS, 0x80000000u | (uint32_t)bus << 16 | (uint32_t)dev << 11 | (uint32_t)fn << 8 | (off & 0xFC));
    outl(CONFIG_DATA, v);
    spin_unlock_irqrestore(&cfg_lock);
}

uint32_t pci_read(struct pci_device *d, uint8_t off, uint8_t width) {
    uint32_t v = cfg_read32(d->info.bus, d->info.dev, d->info.fn, off);
    v >>= (off & 3) * 8;
    if (width == 1) return v & 0xFF;
    if (width == 2) return v & 0xFFFF;
    return v;
}

void pci_write(struct pci_device *d, uint8_t off, uint8_t width, uint32_t value) {
    if (width == 4) { cfg_write32(d->info.bus, d->info.dev, d->info.fn, off, value); return; }
    uint32_t v = cfg_read32(d->info.bus, d->info.dev, d->info.fn, off);
    uint32_t shift = (off & 3) * 8, mask = (width == 1 ? 0xFFu : 0xFFFFu) << shift;
    v = (v & ~mask) | ((value << shift) & mask);
    cfg_write32(d->info.bus, d->info.dev, d->info.fn, off, v);
}

/* BAR'in boyutunu bulma: hepsi 1 yazilir, aygitin sifirda biraktigi bitler boyutu verir. */
static void read_bars(struct pci_device *d) {
    struct pci_info *in = &d->info;
    uint32_t header = pci_read(d, 0x0E, 1) & 0x7F;
    int count = header == 0 ? 6 : header == 1 ? 2 : 0;
    uint16_t cmd = (uint16_t)pci_read(d, 0x04, 2);
    pci_write(d, 0x04, 2, cmd & ~3u);                  /* olcerken adres cozmeyi kapat */
    for (int i = 0; i < count; i++) {
        uint8_t off = 0x10 + i * 4;
        uint32_t orig = pci_read(d, off, 4);
        pci_write(d, off, 4, 0xFFFFFFFF);
        uint32_t probe = pci_read(d, off, 4);
        pci_write(d, off, 4, orig);
        if (orig & 1) {                                 /* G/C portu */
            in->bar_io[i] = 1;
            in->bar[i] = orig & ~3u;
            uint32_t size = ~(probe & ~3u) + 1;
            in->bar_size[i] = probe ? (size & 0xFFFF) : 0;
            continue;
        }
        uint64_t base = orig & ~0xFull, mask = probe & ~0xFull;
        bool is64 = ((orig >> 1) & 3) == 2;
        if (is64 && i + 1 < count) {
            uint8_t hi = off + 4;
            uint32_t orig_hi = pci_read(d, hi, 4);
            pci_write(d, hi, 4, 0xFFFFFFFF);
            uint32_t probe_hi = pci_read(d, hi, 4);
            pci_write(d, hi, 4, orig_hi);
            base |= (uint64_t)orig_hi << 32;
            mask |= (uint64_t)probe_hi << 32;
        } else {
            mask |= 0xFFFFFFFF00000000ull;
        }
        in->bar[i] = base;
        in->bar_size[i] = mask ? (~mask + 1) : 0;
        if (is64) i++;                                  /* ust yarisi bir sonraki BAR'dir */
    }
    pci_write(d, 0x04, 2, cmd);
}

/* Yetenek listesinde (capabilities) MSI'i ara. */
static uint8_t find_cap(struct pci_device *d, uint8_t id) {
    if (!(pci_read(d, 0x06, 2) & (1u << 4))) return 0;     /* yetenek listesi yok */
    uint8_t off = pci_read(d, 0x34, 1) & 0xFC;
    for (int guard = 0; off && guard < 48; guard++) {
        if (pci_read(d, off, 1) == id) return off;
        off = pci_read(d, off + 1, 1) & 0xFC;
    }
    return 0;
}

static void add_device(uint8_t bus, uint8_t dev, uint8_t fn) {
    if (device_count >= MAX_DEVICES) return;
    struct pci_device *d = &devices[device_count++];
    memset(d, 0, sizeof *d);
    d->msi_slot = -1;
    struct pci_info *in = &d->info;
    in->bus = bus; in->dev = dev; in->fn = fn;
    uint32_t id = pci_read(d, 0x00, 4);
    in->vendor = id & 0xFFFF;
    in->device = id >> 16;
    uint32_t cls = pci_read(d, 0x08, 4);
    in->class_code = cls >> 24;
    in->subclass   = (cls >> 16) & 0xFF;
    in->prog_if    = (cls >> 8) & 0xFF;
    in->irq_line   = pci_read(d, 0x3C, 1);
    in->has_msi    = find_cap(d, 0x05) != 0 || find_cap(d, 0x11) != 0;   /* MSI ya da MSI-X */
    read_bars(d);
}

void pci_init(void) {
    for (int bus = 0; bus < 256; bus++) {
        for (uint8_t dev = 0; dev < 32; dev++) {
            uint32_t id = cfg_read32(bus, dev, 0, 0);
            if ((id & 0xFFFF) == 0xFFFF) continue;          /* aygit yok */
            uint8_t header = (cfg_read32(bus, dev, 0, 0x0C) >> 16) & 0xFF;
            int fns = (header & 0x80) ? 8 : 1;              /* cok islevli aygit */
            for (uint8_t fn = 0; fn < fns; fn++) {
                if (fn && (cfg_read32(bus, dev, fn, 0) & 0xFFFF) == 0xFFFF) continue;
                add_device(bus, dev, fn);
            }
        }
    }
}

size_t pci_count(void) { return device_count; }
struct pci_device *pci_get(size_t i) { return i < device_count ? &devices[i] : NULL; }

struct pci_device *pci_find_class(uint8_t cls, uint8_t sub, uint8_t prog_if, size_t *index) {
    for (size_t i = *index; i < device_count; i++) {
        struct pci_info *in = &devices[i].info;
        if (in->class_code == cls && in->subclass == sub && in->prog_if == prog_if) {
            *index = i + 1;
            return &devices[i];
        }
    }
    *index = device_count;
    return NULL;
}

int pci_enable_msi(struct pci_device *d, uint8_t vector, uint32_t lapic_id) {
    uint8_t cap = find_cap(d, 0x05);
    if (!cap) return -1;
    uint16_t ctrl = (uint16_t)pci_read(d, cap + 2, 2);
    bool is64 = ctrl & (1u << 7);
    pci_write(d, cap + 4, 4, 0xFEE00000u | (lapic_id << 12));   /* hedef: bu cekirdegin LAPIC'i */
    if (is64) {
        pci_write(d, cap + 8, 4, 0);
        pci_write(d, cap + 12, 2, vector);                      /* kenar tetiklemeli, sabit teslim */
    } else {
        pci_write(d, cap + 8, 2, vector);
    }
    ctrl &= ~(7u << 4);                                        /* tek mesaj */
    ctrl |= 1;                                                 /* MSI acik */
    pci_write(d, cap + 2, 2, ctrl);
    uint16_t cmd = (uint16_t)pci_read(d, 0x04, 2);
    pci_write(d, 0x04, 2, cmd | (1u << 10));                   /* eski INTx hattini kapat */
    return 0;
}

bool pci_has_msi(struct pci_device *d) { return find_cap(d, 0x05) != 0; }

/* MSI-X: kesme adresleri ayar alaninda degil, aygitin bir BAR'indaki tabloda durur.
 * Her girdi 16 bayt: adres (alt, ust), veri (vektor), denetim (bit 0 = maskeli). */
int pci_enable_msix(struct pci_device *d, uint8_t vector, uint32_t lapic_id) {
    uint8_t cap = find_cap(d, 0x11);
    if (!cap) return -1;
    uint16_t ctrl = (uint16_t)pci_read(d, cap + 2, 2);
    if (!d->msix_table) {
        uint32_t tbl = pci_read(d, cap + 4, 4);
        int bir = tbl & 7;
        if (bir >= PCI_BAR_COUNT || !d->info.bar[bir] || d->info.bar_io[bir]) return -1;
        uint32_t entries = (ctrl & 0x7FF) + 1;
        d->msix_table = vmm_map_mmio(d->info.bar[bir] + (tbl & ~7u), entries * 16);
    }
    uint16_t cmd = (uint16_t)pci_read(d, 0x04, 2);
    pci_write(d, 0x04, 2, cmd | (1u << 1) | (1u << 10));      /* bellek erisimi acik, INTx kapali */
    pci_write(d, cap + 2, 2, ctrl | (1u << 15) | (1u << 14)); /* acik ama hepsi maskeli (ayarlarken) */
    volatile uint32_t *e = d->msix_table;
    e[0] = 0xFEE00000u | (lapic_id << 12);
    e[1] = 0;
    e[2] = vector;
    e[3] = 0;                                                 /* bu girdinin maskesi kalkar */
    pci_write(d, cap + 2, 2, (ctrl | (1u << 15)) & ~(1u << 14));
    return 0;
}

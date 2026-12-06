#include <vmm.h>
#include <pmm.h>
#include <mm.h>
#include <cpu.h>
#include <limine.h>
#include <string.h>
#include <panic.h>
#include <spinlock.h>

#define ADDR_MASK 0x000FFFFFFFFFF000ull
#define HUGE_SIZE (2ull * 1024 * 1024)
#define IDX(virt, shift) (((virt) >> (shift)) & 0x1FF)

/* linker.ld'nin tanimladigi bolum sinirlari */
extern char __kernel_start[], __text_start[], __text_end[];
extern char __rodata_start[], __rodata_end[], __data_start[], __kernel_end[];

static uint64_t *kernel_pml4;
static uint64_t  kernel_cr3;
static uint64_t  table_count;
static bool      nx_supported;

static uint64_t fix_flags(uint64_t flags) {
    return nx_supported ? flags : (flags & ~PTE_NX);
}

static uint64_t *alloc_table(void) {
    uint64_t phys = pmm_alloc_page();
    if (!phys) panic("Sayfa tablosu için bellek kalmadı");
    table_count++;
    uint64_t *t = phys_to_virt(phys);
    memset(t, 0, PAGE_SIZE);
    return t;
}

/* Tablodaki girisin gosterdigi alt tabloyu dondur; yoksa (create ise) olustur. */
static uint64_t *next_level(uint64_t *table, uint64_t index, bool create, uint64_t flags) {
    if (table[index] & PTE_PRESENT) {
        if (table[index] & PTE_HUGE) {
            if (!create) return NULL;
            panic("Büyük sayfanın içine küçük sayfa eşlenemez");
        }
        if (flags & PTE_USER) table[index] |= PTE_USER;
        return phys_to_virt(table[index] & ADDR_MASK);
    }
    if (!create) return NULL;
    uint64_t *t = alloc_table();
    table[index] = virt_to_phys_hhdm(t) | PTE_PRESENT | PTE_WRITE | (flags & PTE_USER);
    return t;
}

bool vmm_map(uint64_t *pml4, uint64_t virt, uint64_t phys, uint64_t flags) {
    uint64_t *pdpt = next_level(pml4, IDX(virt, 39), true, flags);
    uint64_t *pd   = next_level(pdpt, IDX(virt, 30), true, flags);
    uint64_t *pt   = next_level(pd,   IDX(virt, 21), true, flags);
    pt[IDX(virt, 12)] = (phys & ADDR_MASK) | fix_flags(flags) | PTE_PRESENT;
    invlpg(virt);
    return true;
}

/* 2 MiB'lik tek bir buyuk sayfa: HHDM gibi genis alanlar icin cok daha az tablo. */
static void map_huge(uint64_t *pml4, uint64_t virt, uint64_t phys, uint64_t flags) {
    uint64_t *pdpt = next_level(pml4, IDX(virt, 39), true, flags);
    uint64_t *pd   = next_level(pdpt, IDX(virt, 30), true, flags);
    if ((pd[IDX(virt, 21)] & PTE_PRESENT) && !(pd[IDX(virt, 21)] & PTE_HUGE)) return;
    pd[IDX(virt, 21)] = (phys & ADDR_MASK) | fix_flags(flags) | PTE_PRESENT | PTE_HUGE;
}

void vmm_unmap(uint64_t *pml4, uint64_t virt) {
    uint64_t *pdpt = next_level(pml4, IDX(virt, 39), false, 0); if (!pdpt) return;
    uint64_t *pd   = next_level(pdpt, IDX(virt, 30), false, 0); if (!pd) return;
    uint64_t *pt   = next_level(pd,   IDX(virt, 21), false, 0); if (!pt) return;
    pt[IDX(virt, 12)] = 0;
    invlpg(virt);
}

uint64_t vmm_translate(uint64_t *pml4, uint64_t virt) {
    uint64_t e = pml4[IDX(virt, 39)];
    if (!(e & PTE_PRESENT)) return 0;
    uint64_t *pdpt = phys_to_virt(e & ADDR_MASK);
    e = pdpt[IDX(virt, 30)];
    if (!(e & PTE_PRESENT)) return 0;
    uint64_t *pd = phys_to_virt(e & ADDR_MASK);
    e = pd[IDX(virt, 21)];
    if (!(e & PTE_PRESENT)) return 0;
    if (e & PTE_HUGE) return (e & ADDR_MASK & ~(HUGE_SIZE - 1)) + (virt & (HUGE_SIZE - 1));
    uint64_t *pt = phys_to_virt(e & ADDR_MASK);
    e = pt[IDX(virt, 12)];
    if (!(e & PTE_PRESENT)) return 0;
    return (e & ADDR_MASK) + (virt & (PAGE_SIZE - 1));
}

static void map_hhdm_range(uint64_t base, uint64_t end) {
    for (uint64_t p = ALIGN_DOWN(base, HUGE_SIZE); p < end; p += HUGE_SIZE)
        map_huge(kernel_pml4, p + hhdm_offset, p, PTE_WRITE | PTE_NX | PTE_GLOBAL);
}

static void map_kernel_section(struct limine_kernel_address_response *k,
                               char *start, char *end, uint64_t flags) {
    for (uint64_t v = ALIGN_DOWN((uint64_t)start, PAGE_SIZE); v < (uint64_t)end; v += PAGE_SIZE)
        vmm_map(kernel_pml4, v, v - k->virtual_base + k->physical_base, flags | PTE_GLOBAL);
}

void vmm_init(struct limine_memmap_response *mm, struct limine_kernel_address_response *k) {
    /* NX (calistirma yasagi) destegini ac: veri sayfalari kod gibi calistirilamasin. */
    uint32_t a, b, c, d;
    cpuid(0x80000001, 0, &a, &b, &c, &d);
    nx_supported = d & (1u << 20);

    kernel_pml4 = alloc_table();

    /* Ust yarinin (cekirdek alani) 256 PML4 girisinin hepsini simdiden olustur.
     * Ileride her surecin kendi tablosu olacak; bu girisleri kopyalayarak
     * cekirdegi tum sureclerle paylasacagiz. */
    for (int i = 256; i < 512; i++) {
        uint64_t *t = alloc_table();
        kernel_pml4[i] = virt_to_phys_hhdm(t) | PTE_PRESENT | PTE_WRITE;
    }

    /* HHDM: ilk 4 GiB (aygit bellekleri de burada) + bellek haritasindaki her sey */
    map_hhdm_range(0, 4ull << 30);
    for (uint64_t i = 0; i < mm->entry_count; i++) {
        struct limine_memmap_entry *e = mm->entries[i];
        if (e->base + e->length > (4ull << 30)) map_hhdm_range(e->base, e->base + e->length);
    }

    /* Cekirdegin kendisi: her bolum uygun izinlerle */
    map_kernel_section(k, __kernel_start, __text_start, PTE_WRITE | PTE_NX); /* Limine istekleri */
    map_kernel_section(k, __text_start,   __text_end,   0);                  /* kod: oku + calistir */
    map_kernel_section(k, __rodata_start, __rodata_end, PTE_NX);             /* sabitler: sadece oku */
    map_kernel_section(k, __data_start,   __kernel_end, PTE_WRITE | PTE_NX); /* degiskenler */

    kernel_cr3 = virt_to_phys_hhdm(kernel_pml4);
    vmm_load_kernel_space();
}

void vmm_load_kernel_space(void) {
    /* NX biti her cekirdekte ayri acilmali; yoksa NX'li sayfalar "gecersiz" sayilir. */
    if (nx_supported) wrmsr(0xC0000080, rdmsr(0xC0000080) | (1 << 11));
    write_cr3(kernel_cr3);
}

uint64_t *vmm_kernel_pml4(void) { return kernel_pml4; }
uint64_t vmm_kernel_cr3(void) { return kernel_cr3; }

/* ---- MMIO: aygit yazmaclari icin ayrilmis sanal bolge ---- */
#define MMIO_BASE 0xFFFFFF0000000000ull
static uint64_t   mmio_next = MMIO_BASE;
static spinlock_t mmio_lock = SPINLOCK_INIT;

void *vmm_map_mmio(uint64_t phys, uint64_t size) {
    uint64_t offset = phys & (PAGE_SIZE - 1);
    uint64_t pages = ALIGN_UP(size + offset, PAGE_SIZE) / PAGE_SIZE;
    spin_lock_irqsave(&mmio_lock);
    uint64_t virt = mmio_next;
    mmio_next += (pages + 1) * PAGE_SIZE;          /* aralarda bir bos sayfa birak */
    for (uint64_t i = 0; i < pages; i++)
        vmm_map(kernel_pml4, virt + i * PAGE_SIZE, ALIGN_DOWN(phys, PAGE_SIZE) + i * PAGE_SIZE,
                PTE_WRITE | PTE_NOCACHE | PTE_NX | PTE_GLOBAL);
    spin_unlock_irqrestore(&mmio_lock);
    return (void *)(virt + offset);
}

/* ---- Kullanici adres alanlari ---- */

uint64_t *vmm_create_user_space(void) {
    uint64_t *pml4 = alloc_table();
    for (int i = 256; i < 512; i++) pml4[i] = kernel_pml4[i];   /* cekirdek yarisi ortak */
    return pml4;
}

static void free_level(uint64_t *table, int level) {
    for (int i = 0; i < 512; i++) {
        if (!(table[i] & PTE_PRESENT)) continue;
        uint64_t phys = table[i] & ADDR_MASK;
        if (level > 1) free_level(phys_to_virt(phys), level - 1);
        else pmm_free_page(phys);                   /* en alt seviye: veri sayfasi */
    }
    pmm_free_page(virt_to_phys_hhdm(table));
    table_count--;
}

void vmm_destroy_user_space(uint64_t *pml4) {
    for (int i = 0; i < 256; i++) {                 /* sadece kullanici yarisi */
        if (pml4[i] & PTE_PRESENT) free_level(phys_to_virt(pml4[i] & ADDR_MASK), 3);
    }
    pmm_free_page(virt_to_phys_hhdm(pml4));
    table_count--;
}

uint64_t *vmm_get_pte(uint64_t *pml4, uint64_t virt) {
    uint64_t *pdpt = next_level(pml4, IDX(virt, 39), false, 0); if (!pdpt) return NULL;
    uint64_t *pd   = next_level(pdpt, IDX(virt, 30), false, 0); if (!pd) return NULL;
    if (pd[IDX(virt, 21)] & PTE_HUGE) return NULL;
    uint64_t *pt   = next_level(pd,   IDX(virt, 21), false, 0); if (!pt) return NULL;
    return &pt[IDX(virt, 12)];
}

bool vmm_user_range_ok(uint64_t *pml4, uint64_t addr, uint64_t len, bool write) {
    if (len == 0) return true;
    if (addr + len < addr || addr + len > USER_SPACE_END) return false;   /* tasma / cekirdek alani */
    for (uint64_t page = ALIGN_DOWN(addr, PAGE_SIZE); page < addr + len; page += PAGE_SIZE) {
        uint64_t *pte = vmm_get_pte(pml4, page);
        if (!pte || !(*pte & PTE_PRESENT) || !(*pte & PTE_USER)) return false;
        if (write && !(*pte & PTE_WRITE)) return false;
    }
    return true;
}
uint64_t vmm_page_table_count(void) { return table_count; }

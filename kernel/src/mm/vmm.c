#include <vmm.h>
#include <pmm.h>
#include <mm.h>
#include <cpu.h>
#include <limine.h>
#include <string.h>
#include <panic.h>

#define ADDR_MASK 0x000FFFFFFFFFF000ull
#define HUGE_SIZE (2ull * 1024 * 1024)
#define IDX(virt, shift) (((virt) >> (shift)) & 0x1FF)

/* linker.ld'nin tanimladigi bolum sinirlari */
extern char __kernel_start[], __text_start[], __text_end[];
extern char __rodata_start[], __rodata_end[], __data_start[], __kernel_end[];

static uint64_t *kernel_pml4;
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
        if (table[index] & PTE_HUGE) panic("Büyük sayfanın içine küçük sayfa eşlenemez");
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
    if (nx_supported) wrmsr(0xC0000080, rdmsr(0xC0000080) | (1 << 11));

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

    write_cr3(virt_to_phys_hhdm(kernel_pml4));
}

uint64_t *vmm_kernel_pml4(void) { return kernel_pml4; }
uint64_t vmm_page_table_count(void) { return table_count; }

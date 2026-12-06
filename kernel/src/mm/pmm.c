#include <pmm.h>
#include <mm.h>
#include <limine.h>
#include <spinlock.h>
#include <string.h>
#include <panic.h>

uint64_t hhdm_offset;

static uint8_t   *bitmap;
static uint64_t   bitmap_pages;      /* bitmap'in kapsadigi toplam sayfa */
static uint64_t   usable_pages, used_pages;
static uint64_t   search_hint;       /* bos sayfa aramaya buradan basla */
static spinlock_t lock = SPINLOCK_INIT;

static inline void bit_set(uint64_t i)   { bitmap[i / 8] |=  (1 << (i % 8)); }
static inline void bit_clear(uint64_t i) { bitmap[i / 8] &= ~(1 << (i % 8)); }
static inline int  bit_test(uint64_t i)  { return bitmap[i / 8] & (1 << (i % 8)); }

void pmm_init(struct limine_memmap_response *mm) {
    /* 1) Kullanilabilir en yuksek adresi bul: bitmap'in boyu buna gore. */
    uint64_t top = 0;
    for (uint64_t i = 0; i < mm->entry_count; i++) {
        struct limine_memmap_entry *e = mm->entries[i];
        if (e->type == LIMINE_MEMMAP_USABLE || e->type == LIMINE_MEMMAP_BOOTLOADER_RECLAIMABLE ||
            e->type == LIMINE_MEMMAP_KERNEL_AND_MODULES)
            if (e->base + e->length > top) top = e->base + e->length;
    }
    bitmap_pages = top / PAGE_SIZE;
    uint64_t bitmap_bytes = ALIGN_UP((bitmap_pages + 7) / 8, PAGE_SIZE);

    /* 2) Bitmap'i sigdirabilecegimiz ilk bos bolgeye yerlestir. */
    for (uint64_t i = 0; i < mm->entry_count && !bitmap; i++) {
        struct limine_memmap_entry *e = mm->entries[i];
        if (e->type == LIMINE_MEMMAP_USABLE && e->length >= bitmap_bytes)
            bitmap = phys_to_virt(e->base);
    }
    if (!bitmap) panic("Bellek haritası için yer bulunamadı");

    /* 3) Once her seyi dolu say, sonra sadece kullanilabilir bolgeleri bosalt. */
    memset(bitmap, 0xFF, bitmap_bytes);
    for (uint64_t i = 0; i < mm->entry_count; i++) {
        struct limine_memmap_entry *e = mm->entries[i];
        if (e->type != LIMINE_MEMMAP_USABLE) continue;
        uint64_t first = ALIGN_UP(e->base, PAGE_SIZE) / PAGE_SIZE;
        uint64_t last  = ALIGN_DOWN(e->base + e->length, PAGE_SIZE) / PAGE_SIZE;
        for (uint64_t p = first; p < last; p++) { bit_clear(p); usable_pages++; }
    }

    /* 4) Bitmap'in kendi kapladigi sayfalar ve 0. sayfa dolu olmali. */
    uint64_t bm_first = virt_to_phys_hhdm(bitmap) / PAGE_SIZE;
    for (uint64_t p = bm_first; p < bm_first + bitmap_bytes / PAGE_SIZE; p++) bit_set(p);
    used_pages = bitmap_bytes / PAGE_SIZE;
    if (!bit_test(0)) { bit_set(0); used_pages++; }
}

uint64_t pmm_alloc_pages(size_t count) {
    if (count == 0) return 0;
    spin_lock_irqsave(&lock);
    for (int pass = 0; pass < 2; pass++) {
        uint64_t start = pass == 0 ? search_hint : 1;
        uint64_t run = 0;
        for (uint64_t p = start; p < bitmap_pages; p++) {
            if (bit_test(p)) { run = 0; continue; }
            if (++run == count) {
                uint64_t first = p - count + 1;
                for (uint64_t q = first; q <= p; q++) bit_set(q);
                used_pages += count;
                search_hint = p + 1;
                spin_unlock_irqrestore(&lock);
                return first * PAGE_SIZE;
            }
        }
    }
    spin_unlock_irqrestore(&lock);
    return 0;
}

uint64_t pmm_alloc_page(void) { return pmm_alloc_pages(1); }

void pmm_free_pages(uint64_t phys, size_t count) {
    spin_lock_irqsave(&lock);
    uint64_t first = phys / PAGE_SIZE;
    for (uint64_t p = first; p < first + count; p++) {
        if (!bit_test(p)) panic("Zaten boş olan sayfa serbest bırakıldı: %p", (void *)(p * PAGE_SIZE));
        bit_clear(p);
    }
    used_pages -= count;
    if (first < search_hint) search_hint = first;
    spin_unlock_irqrestore(&lock);
}

void pmm_free_page(uint64_t phys) { pmm_free_pages(phys, 1); }

uint64_t pmm_total_pages(void) { return usable_pages; }
uint64_t pmm_used_pages(void)  { return used_pages; }

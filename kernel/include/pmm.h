/* pmm.h - Fiziksel bellek yoneticisi.
 * RAM'i 4 KiB'lik "sayfa"lara boler ve hangisinin dolu/bos oldugunu bir bit
 * haritasinda (bitmap) tutar: her sayfa icin 1 bit (1 = dolu, 0 = bos). */
#pragma once
#include <stdint.h>
#include <stddef.h>

struct limine_memmap_response;

void     pmm_init(struct limine_memmap_response *memmap);
uint64_t pmm_alloc_page(void);              /* fiziksel adres dondurur, yer yoksa 0 */
uint64_t pmm_alloc_pages(size_t count);     /* art arda count sayfa */
void     pmm_free_page(uint64_t phys);
void     pmm_free_pages(uint64_t phys, size_t count);
uint64_t pmm_total_pages(void);
uint64_t pmm_used_pages(void);

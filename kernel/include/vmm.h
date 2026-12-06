/* vmm.h - Sanal bellek yoneticisi (sayfa tablolari).
 * x86_64'te 4 seviyeli tablo vardir: PML4 -> PDPT -> PD -> PT -> sayfa.
 * Her seviye 512 giris icerir; sanal adresin bitleri hangi girisin
 * kullanilacagini belirler. */
#pragma once
#include <stdint.h>
#include <stdbool.h>

#define PTE_PRESENT  (1ull << 0)
#define PTE_WRITE    (1ull << 1)
#define PTE_USER     (1ull << 2)
#define PTE_NOCACHE  (1ull << 4)
#define PTE_HUGE     (1ull << 7)     /* 2 MiB'lik buyuk sayfa */
#define PTE_GLOBAL   (1ull << 8)
#define PTE_NX       (1ull << 63)    /* calistirilamaz */

struct limine_memmap_response;
struct limine_kernel_address_response;

void     vmm_init(struct limine_memmap_response *memmap, struct limine_kernel_address_response *kaddr);
bool     vmm_map(uint64_t *pml4, uint64_t virt, uint64_t phys, uint64_t flags);
void     vmm_unmap(uint64_t *pml4, uint64_t virt);
uint64_t vmm_translate(uint64_t *pml4, uint64_t virt);   /* eslenmemisse 0 */
uint64_t *vmm_kernel_pml4(void);
uint64_t  vmm_kernel_cr3(void);
void      vmm_load_kernel_space(void);          /* diger cekirdekler: NX ac, cekirdek tablolarina gec */

/* Aygit yazmaclarini (MMIO) onbelleksiz esler, sanal adres dondurur. */
void     *vmm_map_mmio(uint64_t phys, uint64_t size);

/* ---- Kullanici adres alanlari ----
 * Alt yari (0 - 0x00007FFFFFFFFFFF) surece ozel, ust yari cekirdekle ortak. */
#define USER_SPACE_END 0x0000800000000000ull

uint64_t *vmm_create_user_space(void);
void      vmm_destroy_user_space(uint64_t *pml4);
/* Kullanici [addr, addr+len) araligina erisebilir mi? (sistem cagrilarinda guvenlik icin) */
bool      vmm_user_range_ok(uint64_t *pml4, uint64_t addr, uint64_t len, bool write);
/* Sayfa girisinin kendisini dondur (yoksa NULL). */
uint64_t *vmm_get_pte(uint64_t *pml4, uint64_t virt);
uint64_t vmm_page_table_count(void);

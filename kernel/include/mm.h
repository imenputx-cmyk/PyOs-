/* mm.h - Bellek yonetimi ortak tanimlari.
 *
 * Fiziksel adres : RAM yongasindaki gercek konum.
 * Sanal adres    : Programin gordugu adres. Islemci, sayfa tablolari
 *                  yardimiyla sanal adresi fiziksele cevirir.
 * HHDM           : "Higher Half Direct Map". Tum fiziksel bellek, sanal adres
 *                  alaninin ust yarisinda sabit bir kaydirmayla gorunur:
 *                  sanal = fiziksel + hhdm_offset. Boylece cekirdek her
 *                  fiziksel sayfaya kolayca ulasir. */
#pragma once
#include <stdint.h>
#include <stddef.h>

#define PAGE_SIZE 4096ul
#define ALIGN_UP(x, a)   (((x) + (a) - 1) & ~((uint64_t)(a) - 1))
#define ALIGN_DOWN(x, a) ((x) & ~((uint64_t)(a) - 1))

extern uint64_t hhdm_offset;

static inline void *phys_to_virt(uint64_t phys) { return (void *)(phys + hhdm_offset); }
static inline uint64_t virt_to_phys_hhdm(const void *virt) { return (uint64_t)virt - hhdm_offset; }

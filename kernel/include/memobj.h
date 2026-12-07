/* memobj.h - Paylasilabilir bellek nesneleri.
 *
 * Mesajlar kucuktur (192 bayt). Bir dosyanin 64 KiB'ini ya da bir disk
 * bolumunu tasimak icin programlar bir "bellek nesnesi" olusturur ve onu
 * tutamak olarak karsi tarafa gonderir. Iki taraf da ayni fiziksel sayfalari
 * kendi adres alanina esler: veri kopyalanmadan paylasilir. */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define MEMOBJ_MAX_BYTES (16ull * 1024 * 1024)

struct memobj {
    int      refs;
    uint32_t pages;
    bool     contiguous;          /* fiziksel olarak art arda (DMA icin) */
    uint64_t phys[];              /* her sayfanin fiziksel adresi */
};

struct memobj *memobj_create(uint64_t bytes, bool contiguous);   /* sifirlanmis */
void           memobj_ref(struct memobj *m);
void           memobj_unref(struct memobj *m);

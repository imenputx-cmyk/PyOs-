/* heap.h - Cekirdek yigini (heap): kmalloc / kfree.
 * Fiziksel bellek yoneticisi sadece 4 KiB'lik sayfalar verir. Kucuk nesneler
 * (orn. 48 baytlik bir yapi) icin bu sayfalari parcalara boleriz. */
#pragma once
#include <stddef.h>

void   heap_init(void);
void  *kmalloc(size_t size);
void  *kzalloc(size_t size);           /* sifirlanmis bellek */
void   kfree(void *ptr);
size_t heap_total_bytes(void);
size_t heap_used_bytes(void);

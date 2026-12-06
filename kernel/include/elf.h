/* elf.h - ELF (Executable and Linkable Format) program dosyalari.
 * Linux'un da kullandigi standart calistirilabilir dosya bicimi. */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* Programin bolumlerini verilen adres alanina yukler; giris noktasini dondurur. */
bool elf_load(uint64_t *pml4, const void *data, size_t size, uint64_t *entry, const char **error);

/* modules.h - Bootloader'in cekirdekle birlikte yukledigi dosyalar.
 * Diskten okuma (5. asama) gelene kadar programlarimiz bu yolla gelir. */
#pragma once
#include <stddef.h>
#include <stdint.h>

struct module { const char *name; const void *data; size_t size; };

struct limine_module_response;

void                 modules_init(struct limine_module_response *resp);
size_t               module_count(void);
const struct module *module_get(size_t i);
const struct module *module_find(const char *name);

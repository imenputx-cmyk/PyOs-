/* services.h - Acilista baslayan servisler ve gozetmen.
 * Mikrocekirdekte suruculer siradan programlardir. Hangisinin hangi donanima
 * (G/C portu, kesme) erisebilecegini cekirdek buradaki listeye gore belirler.
 * Bir surucu cokerse gozetmen onu yeniden baslatir; sistemin geri kalani etkilenmez. */
#pragma once
#include <stddef.h>
#include <stdint.h>

void services_start(void);           /* isim sunucusu + suruculer + gozetmen */

struct service_info { const char *name; uint64_t pid; uint32_t restarts; };
size_t services_snapshot(struct service_info *out, size_t max);

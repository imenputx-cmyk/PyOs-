/* smp.h - Cok cekirdek (Symmetric Multi-Processing) destegi.
 *
 * Her islemci cekirdegi icin bir "struct cpu" vardir. Bir cekirdek kendi
 * yapisina GS yazmaci uzerinden ulasir: GS'nin taban adresi o cekirdegin
 * struct cpu'sunu gosterir. Boylece ayni kod her cekirdekte calisirken
 * this_cpu() hep "kendi" bilgisini dondurur. */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <gdt.h>

#define MAX_CPUS 64

struct thread;

struct cpu {
    struct cpu    *self;           /* GS:0 - this_cpu() bunu okur (ilk alan olmali!) */
    uint32_t       id;             /* 0, 1, 2... (0 = acilis cekirdegi, BSP) */
    uint32_t       lapic_id;       /* donanimdaki APIC numarasi */
    struct thread *current;        /* su an calisan gorev */
    struct thread *idle;           /* yapacak is yokken calisan bos gorev */
    struct thread *prev;           /* yeni birakilan, kuyruga konmayi bekleyen gorev */
    uint32_t       slice_left;     /* mevcut gorevin kalan sure dilimi (tik) */
    uint64_t       ticks;          /* bu cekirdegin zamanlayici kesmesi sayisi */
    uint64_t       idle_ticks;     /* bunlarin kaci bos geciyor */
    volatile bool  online;
    uint64_t       kicks_sent;     /* bu cekirdege gonderilen "is var" uyandirmalari */
    uint64_t       kicks_got;      /* bunlardan kaci bos gorevdeyken geldi */
    bool           handoff_pending; /* dogrudan devirle kuyruk basina gorev koyduk, henuz gecmedik */
    uint64_t       gdt[GDT_ENTRIES] __attribute__((aligned(16)));
    struct tss     tss __attribute__((aligned(16)));
};

static inline struct cpu *this_cpu(void) {
    struct cpu *c;
    __asm__ volatile ("mov %%gs:0, %0" : "=r"(c));
    return c;
}

struct limine_smp_response;

void        smp_init_bsp(uint32_t bsp_lapic_id);       /* en erken: GS ve GDT */
void        smp_start_aps(struct limine_smp_response *smp);  /* diger cekirdekleri uyandir */
uint32_t    cpu_count(void);
struct cpu *cpu_get(uint32_t id);

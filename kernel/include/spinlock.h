/* spinlock.h - Donen kilit (spinlock).
 * Birden fazla islemci cekirdegi (SMP) ayni veriye ayni anda dokunmasin diye
 * kullanilir: kilidi alamayan cekirdek, kilit bosalana kadar "doner" (bekler).
 * _irqsave surumleri ayrica kesmeleri kapatir; boylece kilidi tutan kod bir
 * kesme tarafindan bolunup ayni kilidi tekrar istemez (kilitlenme olmaz). */
#pragma once
#include <stdint.h>

typedef struct {
    volatile int locked;
    uint64_t     saved_flags;
} spinlock_t;

#define SPINLOCK_INIT { 0, 0 }

static inline void spin_lock(spinlock_t *l) {
    while (__atomic_exchange_n(&l->locked, 1, __ATOMIC_ACQUIRE))
        while (l->locked) __asm__ volatile ("pause");
}

static inline void spin_unlock(spinlock_t *l) {
    __atomic_store_n(&l->locked, 0, __ATOMIC_RELEASE);
}

static inline void spin_lock_irqsave(spinlock_t *l) {
    uint64_t flags;
    __asm__ volatile ("pushfq; pop %0; cli" : "=r"(flags) : : "memory");
    spin_lock(l);
    l->saved_flags = flags;
}

static inline void spin_unlock_irqrestore(spinlock_t *l) {
    uint64_t flags = l->saved_flags;
    spin_unlock(l);
    if (flags & (1 << 9)) __asm__ volatile ("sti" ::: "memory");
}

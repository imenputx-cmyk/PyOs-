/* sched.h - Gorev (thread) zamanlayici.
 *
 * Her gorevin kendi cekirdek yigini ve kaydedilmis yazmaclari vardir.
 * Zamanlayici kesmesi geldiginde mevcut gorevin yazmaclari kaydedilir,
 * siradaki gorevin yazmaclari yuklenir: islemci artik o gorevi calistirir.
 * Bu "onleyici" (preemptive) cok gorevlilik: bir gorev sonsuz donguye girse
 * bile diger gorevler calismaya devam eder.
 *
 * Hazir gorevler tek bir ortak kuyrukta bekler; bos kalan her cekirdek
 * kuyruktan siradakini alir. Boylece isler cekirdeklere kendiliginden dagilir. */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <cpu.h>

#define TIME_SLICE_MS   10
#define KERNEL_STACK_PAGES 4          /* 16 KiB */

enum thread_state { THREAD_READY, THREAD_RUNNING, THREAD_SLEEPING, THREAD_BLOCKED, THREAD_DEAD };

struct regs;
struct process;

struct thread {
    uint64_t          tid;
    char              name[32];
    enum thread_state state;
    struct regs      *regs;            /* kesildigi anda kaydedilen yazmaclar */
    uint64_t          kstack_phys;     /* cekirdek yigini (0: bos gorev, kendi yigini yok) */
    uint64_t          kstack_top;
    struct process   *proc;            /* kullanici sureci (cekirdek gorevi ise NULL) */
    uint64_t          wake_at;         /* uyuyorsa: uyanma zamani (ms) */
    uint64_t          cpu_ticks;       /* toplam calisma suresi (ms) */
    int               last_cpu;
    bool              idle;
    bool              on_cpu;          /* bir cekirdekte calisiyor ya da yeni birakildi */
    bool              handoff;         /* birazdan bekleyecek: uyandirdigini ayni cekirdekte calistir */
    bool              donated;         /* devirle uyandi: uyandiranin kalan sure dilimini kullanir */
    uint8_t          *fpu;             /* kullanici gorevi: FPU/SSE yazmaclari (16 bayt hizali), cekirdek: NULL */
    uint8_t           fpu_area[FPU_AREA_SIZE + 16];
    struct thread    *next;            /* hazir / uyku kuyrugu baglantisi */
    struct thread    *all_next;        /* tum gorevler listesi */
    struct thread    *wait_next;       /* bekleme kuyrugu baglantisi */
};

/* Bekleme kuyrugu: bir olayi (mesaj, bos yer...) bekleyen gorevler.
 * Kuyrugu koruyan kilidi cagiran tutar; kesmeler kapali olmalidir. */
struct waitq { struct thread *head, *tail; };

/* Mevcut gorevi kuyruga ekle, kilidi birak, uyu; uyaninca kilidi tekrar al. */
struct spinlock_s;
void waitq_sleep(struct waitq *wq, void *spinlock);
void waitq_wake_one(struct waitq *wq);
void waitq_wake_all(struct waitq *wq);

/* "gorevler" komutu icin anlik goruntu */
struct thread_info {
    uint64_t tid, pid, cpu_ticks;
    char     name[32];
    enum thread_state state;
    int      cpu;
    bool     idle;
};

void           sched_init(void);
__attribute__((noreturn)) void sched_start_cpu(void);   /* bu cekirdek bos goreve donusur */
bool           sched_can_sleep(void);

struct thread *thread_create_kernel(const char *name, void (*fn)(void *), void *arg);
/* args: programin ilk uc arguman yazmaci (rdi, rsi, rdx) -> main(argc, argv, envp) */
struct thread *thread_create_user(struct process *p, const char *name, uint64_t entry, uint64_t user_rsp,
                                  const uint64_t args[3]);
struct thread *thread_current(void);

void           thread_yield(void);
void           thread_sleep_ms(uint64_t ms);
__attribute__((noreturn)) void thread_exit(void);

/* Engelleme: bir olayi beklemek icin. Once thread_prepare_block(), sonra
 * thread_yield(). Olay olunca baskasi thread_unblock() cagirir. */
void           thread_prepare_block(void);
void           thread_unblock(struct thread *t);
/* Gorevi durdurulmak uzere uyandir (bekliyor/uyuyorsa). */
void           sched_interrupt(struct thread *t);
/* Mevcut gorevin sureci durduruldu mu? (bekleme donguleri bunu kontrol eder) */
bool           thread_killed(void);
/* Istek/cevap islemi bitti: devredilen gorev hala bekliyorsa bos bir cekirdegi uyandir. */
void           sched_handoff_finish(void);

/* Kesme isleyicilerinden: */
struct regs   *sched_tick(struct regs *r);        /* zamanlayici kesmesi */
struct regs   *schedule(struct regs *r);           /* siradaki goreve gec */
struct regs   *sched_exit_current(struct regs *r); /* mevcut gorevi oldur ve gec */
void           sched_after_switch(void);

size_t         sched_snapshot(struct thread_info *out, size_t max);
const char    *thread_state_name(enum thread_state s);

/* process.h - Kullanici surecleri.
 * Surec = calisan bir program: kendi adres alani (sayfa tablolari) ve
 * gorev(ler)i vardir. Bir surec cokerse sadece o kapanir, sistem calismaya devam eder. */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <ipc.h>
#include <pyos/syscalls.h>

struct pci_device;
struct memobj;

#define USER_STACK_TOP   0x00007FFFFFFFF000ull
#define USER_STACK_PAGES 16                         /* 64 KiB */

struct regs;

/* Surecin baslarken alacagi ozel izinler (suruculer icin). */
struct spawn_opts {
    uint16_t io_base, io_count;     /* erisebilecegi G/C portlari */
    uint16_t irq_mask;              /* baglayabilecegi kesmeler (bit = IRQ) */
    bool     name_server;           /* isim sunucusu mu (bootstrap alma hakki) */
    struct pci_device *pci;         /* yonettigi PCI aygiti (ayar alani, MMIO, MSI) */
    bool     dma;                   /* fiziksel adres ogrenebilir (DMA yapan suruculer) */
    bool     fb;                    /* ekran bellegini alabilir (pencere sunucusu) */
};

/* Surecin adres alanina eslenmis bellek nesneleri ve aygit yazmaclari */
struct mapping {
    uint64_t        va;
    uint64_t        pages;
    struct memobj  *obj;            /* NULL: aygit bellegi (MMIO) */
    struct mapping *next;
};

#define USER_MAP_BASE 0x0000100000000000ull        /* eslemeler buradan yukari */


struct process {
    uint64_t            pid;
    char                name[32];
    uint64_t           *pml4;          /* surecin sayfa tablosu */
    uint64_t            cr3;
    int                 thread_count;
    struct handle_table handles;       /* portlara erisim tutamaklari */
    struct spawn_opts   perms;
    struct mapping     *maps;
    uint64_t            map_next;      /* bir sonraki esleme adresi */
    int                 exit_code;
    uint64_t            parent;        /* baslatan surec (0: cekirdek) */
    volatile bool       killed;        /* durduruldu: kullanici moduna donmeden kapanacak */
    struct thread      *thread;        /* surecin gorevi */
    struct process     *next;
};

/* ELF dosyasindan yeni surec baslat. Hata olursa NULL ve *error'a aciklama.
 * args: "arg0\0arg1\0...\0" ardindan istege bagli "\0" ve ortam "AD=DEGER\0..." (NULL olabilir) */
struct process *process_spawn(const char *name, const void *elf, size_t size,
                              const struct spawn_opts *opts, const char *args, size_t args_len,
                              const char **error);
/* Surec bitene kadar bekle; cikis kodunu dondur (cokerse -1). */
int             process_wait(uint64_t pid);
/* Yakin zamanda biten surecin cikis kodu (bulunamazsa false) */
bool            process_exit_status(uint64_t pid, int *code);

int64_t process_map_mem(struct process *p, struct memobj *obj);         /* adres ya da -hata */
int64_t process_map_mmio(struct process *p, uint64_t phys, uint64_t size);
int     process_unmap(struct process *p, uint64_t va);
int64_t process_map_fb(struct process *p);   /* ekrani surece ver; surec bitince konsola doner */
int     process_fb_mode(struct process *p, uint64_t w, uint64_t h);   /* sadece ekrani tutan surec */

struct process_info { uint64_t pid; char name[32]; int handles; };
size_t          process_snapshot(struct process_info *out, size_t max);
bool            process_alive(uint64_t pid);
size_t          process_count(void);
void            process_thread_exited(struct process *p);   /* sched cagirir */
struct process *process_current(void);
/* Herhangi bir surec bitene kadar bekle (gozetmen kullanir). */
void            process_wait_any_exit(uint64_t *seen_exits);

/* Sureci durdur. caller: isteyen surec (NULL = cekirdek). Sadece kendini ya da
 * kendi baslattigi (alt) surecleri durdurabilir; hedefin alt surecleri de durur. Bekliyorsa uyandirilir, kullanici
 * moduna donerken kapatilir. */
int             process_kill(struct process *caller, uint64_t pid);

/* Kullanici programi bir istisnaya yol acti: sureci kapat, baska goreve gec. */
struct regs    *process_fault(struct regs *r);

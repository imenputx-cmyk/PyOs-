/* process.h - Kullanici surecleri.
 * Surec = calisan bir program: kendi adres alani (sayfa tablolari) ve
 * gorev(ler)i vardir. Bir surec cokerse sadece o kapanir, sistem calismaya devam eder. */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define USER_STACK_TOP   0x00007FFFFFFFF000ull
#define USER_STACK_PAGES 16                         /* 64 KiB */

struct regs;

struct process {
    uint64_t        pid;
    char            name[32];
    uint64_t       *pml4;          /* surecin sayfa tablosu */
    uint64_t        cr3;
    int             thread_count;
    struct process *next;
};

/* ELF dosyasindan yeni surec baslat. Hata olursa NULL ve *error'a aciklama. */
struct process *process_spawn(const char *name, const void *elf, size_t size, const char **error);
bool            process_alive(uint64_t pid);
size_t          process_count(void);
void            process_thread_exited(struct process *p);   /* sched cagirir */
struct process *process_current(void);

/* Kullanici programi bir istisnaya yol acti: sureci kapat, baska goreve gec. */
struct regs    *process_fault(struct regs *r);

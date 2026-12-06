#include <process.h>
#include <sched.h>
#include <elf.h>
#include <vmm.h>
#include <pmm.h>
#include <heap.h>
#include <mm.h>
#include <smp.h>
#include <interrupts.h>
#include <kprintf.h>
#include <console.h>
#include <spinlock.h>
#include <string.h>
#include <cpu.h>

static struct process *processes;
static uint64_t        next_pid = 1;
static spinlock_t      lock = SPINLOCK_INIT;

/* Surec cikislarini bekleyenler (gozetmen) */
static spinlock_t      exit_lock = SPINLOCK_INIT;
static struct waitq    exit_waiters;
static uint64_t        exit_count;

static void destroy(struct process *p) {
    spin_lock_irqsave(&lock);
    for (struct process **pp = &processes; *pp; pp = &(*pp)->next)
        if (*pp == p) { *pp = p->next; break; }
    spin_unlock_irqrestore(&lock);
    ipc_close_all(&p->handles);        /* portlari kapat: bekleyenler "karsi taraf yok" alir */
    vmm_destroy_user_space(p->pml4);
    kfree(p);

    uint64_t f = irq_save();
    spin_lock(&exit_lock);
    exit_count++;
    waitq_wake_all(&exit_waiters);
    spin_unlock(&exit_lock);
    irq_restore(f);
}

void process_wait_any_exit(uint64_t *seen) {
    uint64_t f = irq_save();
    spin_lock(&exit_lock);
    while (exit_count == *seen) waitq_sleep(&exit_waiters, &exit_lock);
    *seen = exit_count;
    spin_unlock(&exit_lock);
    irq_restore(f);
}

struct process *process_spawn(const char *name, const void *elf, size_t size,
                              const struct spawn_opts *opts, const char **error) {
    struct process *p = kzalloc(sizeof *p);
    if (!p) { *error = "bellek yetmedi"; return NULL; }
    strncpy_safe(p->name, name, sizeof p->name);
    if (opts) p->perms = *opts;
    ipc_give_bootstrap(&p->handles, p->perms.name_server);
    p->pml4 = vmm_create_user_space();
    p->cr3  = virt_to_phys_hhdm(p->pml4);

    uint64_t entry;
    if (!elf_load(p->pml4, elf, size, &entry, error)) {
        ipc_close_all(&p->handles); vmm_destroy_user_space(p->pml4); kfree(p); return NULL;
    }

    /* Kullanici yigini: adres alaninin tepesinde 64 KiB */
    for (uint64_t i = 1; i <= USER_STACK_PAGES; i++) {
        uint64_t phys = pmm_alloc_page();
        if (!phys) {
            *error = "bellek yetmedi";
            ipc_close_all(&p->handles); vmm_destroy_user_space(p->pml4); kfree(p); return NULL;
        }
        memset(phys_to_virt(phys), 0, PAGE_SIZE);
        vmm_map(p->pml4, USER_STACK_TOP - i * PAGE_SIZE, phys, PTE_USER | PTE_WRITE | PTE_NX);
    }

    spin_lock_irqsave(&lock);
    p->pid = next_pid++;
    p->thread_count = 1;
    p->next = processes;
    processes = p;
    spin_unlock_irqrestore(&lock);

    if (!thread_create_user(p, name, entry, USER_STACK_TOP)) {
        *error = "görev oluşturulamadı"; destroy(p); return NULL;
    }
    return p;
}

void process_thread_exited(struct process *p) {
    if (__atomic_sub_fetch(&p->thread_count, 1, __ATOMIC_ACQ_REL) == 0) destroy(p);
}

bool process_alive(uint64_t pid) {
    bool found = false;
    spin_lock_irqsave(&lock);
    for (struct process *p = processes; p; p = p->next) if (p->pid == pid) { found = true; break; }
    spin_unlock_irqrestore(&lock);
    return found;
}

size_t process_snapshot(struct process_info *out, size_t max) {
    size_t n = 0;
    spin_lock_irqsave(&lock);
    for (struct process *p = processes; p && n < max; p = p->next, n++) {
        out[n].pid = p->pid;
        strncpy_safe(out[n].name, p->name, sizeof out[n].name);
        out[n].handles = ipc_handle_count(&p->handles);
    }
    spin_unlock_irqrestore(&lock);
    return n;
}

size_t process_count(void) {
    size_t n = 0;
    spin_lock_irqsave(&lock);
    for (struct process *p = processes; p; p = p->next) n++;
    spin_unlock_irqrestore(&lock);
    return n;
}

struct process *process_current(void) {
    struct thread *t = thread_current();
    return t ? t->proc : NULL;
}

struct regs *process_fault(struct regs *r) {
    struct process *p = process_current();
    uint32_t old = console_get_color();
    console_set_color(CONSOLE_RED);
    kprintf("[%s (süreç %lu)] %s", p ? p->name : "?", p ? p->pid : 0, exception_name(r->vector));
    if (r->vector == 14) kprintf(" (adres %p)", (void *)read_cr2());
    kprintf(" -> süreç sonlandırıldı.\n");
    console_set_color(old);
    return sched_exit_current(r);
}

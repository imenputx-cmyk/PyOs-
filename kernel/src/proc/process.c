#include <process.h>
#include <fb.h>
#include <console.h>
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
#include <memobj.h>
#include <pyos/syscalls.h>

static struct process *processes;
static uint64_t        next_pid = 1;
static spinlock_t      lock = SPINLOCK_INIT;

/* Surec cikislarini bekleyenler (gozetmen) */
static spinlock_t      exit_lock = SPINLOCK_INIT;
static struct waitq    exit_waiters;
static uint64_t        exit_count;

/* Son bitenlerin cikis kodlari (wait icin) */
#define EXIT_RING 32
static struct { uint64_t pid; int code; } exit_ring[EXIT_RING];
static uint32_t exit_ring_next;

static void unmap_pages(struct process *p, struct mapping *m) {
    for (uint64_t i = 0; i < m->pages; i++) vmm_unmap(p->pml4, m->va + i * PAGE_SIZE);
    if (m->obj) memobj_unref(m->obj);
}

static uint64_t fb_owner;          /* ekrani tutan surec (0 = konsol) */

static void destroy(struct process *p) {
    /* Cikis kodunu surec listeden cikmadan ONCE kaydet: "calismiyor" goren
     * process_wait kodu her zaman bulsun. */
    uint64_t f = irq_save();
    spin_lock(&exit_lock);
    exit_ring[exit_ring_next % EXIT_RING].pid = p->pid;
    exit_ring[exit_ring_next % EXIT_RING].code = p->exit_code;
    exit_ring_next++;
    spin_unlock(&exit_lock);
    irq_restore(f);

    spin_lock_irqsave(&lock);
    for (struct process **pp = &processes; *pp; pp = &(*pp)->next)
        if (*pp == p) { *pp = p->next; break; }
    spin_unlock_irqrestore(&lock);
    ipc_close_all(&p->handles);        /* portlari kapat: bekleyenler "karsi taraf yok" alir */
    /* Paylasilan sayfalar ve aygit bellegi surece ait degil: adres alani silinmeden
     * once eslemeyi kaldir ki onlari "serbest" sanip geri vermesin. */
    while (p->maps) {
        struct mapping *m = p->maps;
        p->maps = m->next;
        unmap_pages(p, m);
        kfree(m);
    }
    vmm_destroy_user_space(p->pml4);
    uint64_t pid = p->pid;
    if (__atomic_compare_exchange_n(&fb_owner, &pid, 0, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        screen_restore();                  /* ekrani tutan surec gitti: konsolu geri ciz */
    kfree(p);

    f = irq_save();
    spin_lock(&exit_lock);
    exit_count++;
    waitq_wake_all(&exit_waiters);
    spin_unlock(&exit_lock);
    irq_restore(f);
}

void process_wait_any_exit(uint64_t *seen) {
    uint64_t f = irq_save();
    spin_lock(&exit_lock);
    while (exit_count == *seen && !thread_killed()) waitq_sleep(&exit_waiters, &exit_lock);
    *seen = exit_count;
    spin_unlock(&exit_lock);
    irq_restore(f);
}

bool process_exit_status(uint64_t pid, int *code) {
    bool found = false;
    uint64_t f = irq_save();
    spin_lock(&exit_lock);
    for (uint32_t i = 0; i < EXIT_RING; i++)
        if (exit_ring[i].pid == pid) { *code = exit_ring[i].code; found = true; }
    spin_unlock(&exit_lock);
    irq_restore(f);
    return found;
}

int process_wait(uint64_t pid) {
    for (;;) {
        uint64_t f = irq_save();
        spin_lock(&exit_lock);
        uint64_t seen = exit_count;
        spin_unlock(&exit_lock);
        irq_restore(f);
        if (!process_alive(pid)) break;
        if (thread_killed()) return -E_INTR;
        process_wait_any_exit(&seen);
    }
    int code = 0;
    uint64_t f = irq_save();
    spin_lock(&exit_lock);
    for (uint32_t i = 0; i < EXIT_RING; i++) if (exit_ring[i].pid == pid) code = exit_ring[i].code;
    spin_unlock(&exit_lock);
    irq_restore(f);
    return code;
}

/* ---- Eslemeler ---- */

static int64_t add_mapping(struct process *p, struct memobj *obj, uint64_t phys, uint64_t pages, uint64_t flags) {
    struct mapping *m = kzalloc(sizeof *m);
    if (!m) return -E_NOMEM;
    m->va = p->map_next;
    m->pages = pages;
    m->obj = obj;
    p->map_next += (pages + 1) * PAGE_SIZE;          /* aralarda bos bir sayfa: tasmalar yakalansin */
    for (uint64_t i = 0; i < pages; i++)
        vmm_map(p->pml4, m->va + i * PAGE_SIZE, obj ? obj->phys[i] : phys + i * PAGE_SIZE, flags);
    m->next = p->maps;
    p->maps = m;
    return (int64_t)m->va;
}

int64_t process_map_mem(struct process *p, struct memobj *obj) {
    int64_t va = add_mapping(p, obj, 0, obj->pages, PTE_USER | PTE_WRITE | PTE_NX);
    if (va < 0) memobj_unref(obj);
    return va;
}

int64_t process_map_mmio(struct process *p, uint64_t phys, uint64_t size) {
    uint64_t off = phys & (PAGE_SIZE - 1);
    uint64_t pages = ALIGN_UP(size + off, PAGE_SIZE) / PAGE_SIZE;
    int64_t va = add_mapping(p, NULL, phys - off, pages, PTE_USER | PTE_WRITE | PTE_NOCACHE | PTE_NX);
    return va < 0 ? va : va + (int64_t)off;
}

int64_t process_map_fb(struct process *p) {
    if (!p->perms.fb) return -E_PERM;
    uint64_t none = 0;
    if (__atomic_load_n(&fb_owner, __ATOMIC_ACQUIRE) == p->pid)  /* cozunurluk degisti: yeniden esle */
        return process_map_mmio(p, fb_phys(), (uint64_t)fb_stride() * fb_height());
    if (!__atomic_compare_exchange_n(&fb_owner, &none, p->pid, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        return -E_AGAIN;                   /* ekran zaten baskasinda */
    int64_t va = process_map_mmio(p, fb_phys(), (uint64_t)fb_stride() * fb_height());
    if (va < 0) { fb_owner = 0; return va; }
    console_set_suspended(true);
    return va;
}

int process_fb_mode(struct process *p, uint64_t w, uint64_t h) {
    if (!p->perms.fb || __atomic_load_n(&fb_owner, __ATOMIC_ACQUIRE) != p->pid) return -E_PERM;
    if (!w && !h) return fb_can_set_mode() ? 0 : -E_NOSYS;     /* sadece soru */
    if (w > 0xFFFF || h > 0xFFFF) return -E_INVAL;
    return fb_set_mode((uint32_t)w, (uint32_t)h);
}

int process_unmap(struct process *p, uint64_t va) {
    va = ALIGN_DOWN(va, PAGE_SIZE);
    for (struct mapping **pp = &p->maps; *pp; pp = &(*pp)->next) {
        struct mapping *m = *pp;
        if (m->va != va) continue;
        *pp = m->next;
        unmap_pages(p, m);
        kfree(m);
        return 0;
    }
    return -E_INVAL;
}

/* Argumanlari yeni surecin yiginina yerlestir: once metinler, altina argv ve envp dizileri. */
static bool push_args(struct process *p, const char *name, const char *args, size_t len, uint64_t out[3], uint64_t *rsp) {
    char fallback[34];
    if (!args || len == 0) {                       /* arguman yoksa argv[0] = program adi */
        size_t n = strlen(name);
        memcpy(fallback, name, n + 1);
        args = fallback; len = n + 1;
    }
    if (len > SPAWN_ARGS_MAX || args[len - 1] != '\0') return false;

    uint64_t page_va = USER_STACK_TOP - PAGE_SIZE;
    uint8_t *page = phys_to_virt(vmm_translate(p->pml4, page_va));
    uint64_t str_va = USER_STACK_TOP - ALIGN_UP(len, 16);
    memcpy(page + (str_va - page_va), args, len);

    /* Metinleri say: bos metne kadar argv, sonrasi ortam */
    uint64_t ptrs[130];
    int argc = 0, envc = 0, n = 0;
    bool env = false;
    for (size_t i = 0; i < len; ) {
        size_t l = strlen(args + i);
        if (l == 0 && !env) { env = true; i++; ptrs[n++] = 0; continue; }   /* argv sonu */
        if (l == 0) break;
        if (n >= 128) return false;
        ptrs[n++] = str_va + i;
        if (env) envc++; else argc++;
        i += l + 1;
    }
    if (!env) ptrs[n++] = 0;                       /* argv sonu */
    ptrs[n++] = 0;                                 /* envp sonu */

    uint64_t arr_va = ALIGN_DOWN(str_va - n * 8, 16);
    memcpy(page + (arr_va - page_va), ptrs, n * 8);
    out[0] = (uint64_t)argc;
    out[1] = arr_va;
    out[2] = arr_va + (uint64_t)(argc + 1) * 8;
    *rsp = arr_va - 16;                            /* 16 bayt hizali */
    (void)envc;
    return true;
}

struct process *process_spawn(const char *name, const void *elf, size_t size,
                              const struct spawn_opts *opts, const char *args, size_t args_len,
                              const char **error) {
    struct process *p = kzalloc(sizeof *p);
    if (!p) { *error = "bellek yetmedi"; return NULL; }
    strncpy_safe(p->name, name, sizeof p->name);
    if (opts) p->perms = *opts;
    p->map_next  = USER_MAP_BASE;
    p->exit_code = -1;                             /* cikis cagrisi yapmadan biterse: coktu */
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

    uint64_t regs_args[3], rsp;
    if (!push_args(p, p->name, args, args_len, regs_args, &rsp)) {
        *error = "geçersiz argümanlar";
        ipc_close_all(&p->handles); vmm_destroy_user_space(p->pml4); kfree(p); return NULL;
    }

    struct process *parent = process_current();
    p->parent = parent ? parent->pid : 0;
    spin_lock_irqsave(&lock);
    p->pid = next_pid++;
    p->thread_count = 1;
    p->next = processes;
    processes = p;
    /* Gorev olusturulurken listeyi kilitli tutuyoruz: process_kill p->thread'i
     * hazir olmadan gormesin. (Gorev hemen baska cekirdekte calisabilir.) */
    p->thread = thread_create_user(p, name, entry, rsp, regs_args);
    spin_unlock_irqrestore(&lock);
    if (!p->thread) {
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

static struct process *find_locked(uint64_t pid) {
    for (struct process *p = processes; p; p = p->next) if (p->pid == pid) return p;
    return NULL;
}

/* anc, p'nin atasi mi? (p'den yukari dogru en fazla 32 kusak) */
static bool is_ancestor_locked(uint64_t anc, struct process *p) {
    for (int depth = 0; p && p->parent && depth < 32; depth++) {
        if (p->parent == anc) return true;
        p = find_locked(p->parent);
    }
    return false;
}

static void kill_locked(struct process *t) {
    if (t->killed) return;
    t->exit_code = EXIT_KILLED;
    __atomic_store_n(&t->killed, true, __ATOMIC_SEQ_CST);
    if (t->thread) sched_interrupt(t->thread);
}

int process_kill(struct process *caller, uint64_t pid) {
    int err = 0;
    spin_lock_irqsave(&lock);
    struct process *t = find_locked(pid);
    if (!t) err = -E_SRCH;
    else if (caller && caller != t && !is_ancestor_locked(caller->pid, t)) err = -E_PERM;
    if (!err) {
        /* Once alt surecler (kabugun baslattigi program gibi), sonra kendisi:
         * terminal kapaninca icindeki her sey kapanir. */
        for (struct process *p = processes; p; p = p->next)
            if (p != t && is_ancestor_locked(t->pid, p)) kill_locked(p);
        kill_locked(t);
    }
    spin_unlock_irqrestore(&lock);
    return err;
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

#include <sched.h>
#include <process.h>
#include <interrupts.h>
#include <smp.h>
#include <gdt.h>
#include <apic.h>
#include <timer.h>
#include <ipc.h>
#include <vmm.h>
#include <pmm.h>
#include <heap.h>
#include <mm.h>
#include <cpu.h>
#include <spinlock.h>
#include <string.h>
#include <panic.h>

static spinlock_t     sched_lock = SPINLOCK_INIT;
static struct thread *ready_head, *ready_tail;     /* hazir gorevler (FIFO) */
static struct thread *sleep_head;                  /* uyuyanlar (uyanma zamanina gore sirali) */
static struct thread *all_threads;
static uint64_t       next_tid = 1;
static volatile bool  running;                     /* zamanlayici basladi mi? */

/* ---- Kuyruk islemleri (sched_lock tutulurken) ---- */

static void ready_push(struct thread *t) {
    t->state = THREAD_READY;
    t->next = NULL;
    if (ready_tail) ready_tail->next = t; else ready_head = t;
    ready_tail = t;
}

/* Kuyrugun basina: bir sonraki secilen bu olsun (dogrudan devir). */
static void ready_push_front(struct thread *t) {
    t->state = THREAD_READY;
    t->next = ready_head;
    ready_head = t;
    if (!ready_tail) ready_tail = t;
}

/* Hazir kuyruguna is geldi: uyuyan (bos) bir cekirdek varsa hemen uyandir.
 * Yoksa o cekirdek isi ancak bir sonraki zamanlayici tikinde (1 ms) fark ederdi. */
static void kick_idle_cpu(void) {
    if (!running) return;
    struct cpu *self = this_cpu();
    for (uint32_t i = 0; i < cpu_count(); i++) {
        struct cpu *c = cpu_get(i);
        if (c == self || !c->online || !c->current || !c->current->idle) continue;
        c->kicks_sent++;
        lapic_send_ipi(c->lapic_id, VEC_RESCHED);
        return;
    }
}

static struct thread *ready_pop(void) {
    struct thread *t = ready_head;
    if (t) { ready_head = t->next; if (!ready_head) ready_tail = NULL; t->next = NULL; }
    return t;
}

static void sleep_insert(struct thread *t) {
    struct thread **pp = &sleep_head;
    while (*pp && (*pp)->wake_at <= t->wake_at) pp = &(*pp)->next;
    t->next = *pp;
    *pp = t;
}

static void wake_sleepers(void) {
    uint64_t now = timer_ticks();
    while (sleep_head && sleep_head->wake_at <= now) {
        struct thread *t = sleep_head;
        sleep_head = t->next;
        ready_push(t);
    }
}

static void all_remove(struct thread *t) {
    for (struct thread **pp = &all_threads; *pp; pp = &(*pp)->all_next)
        if (*pp == t) { *pp = t->all_next; return; }
}

/* ---- Gorev olusturma ---- */

static struct thread *thread_alloc(const char *name) {
    struct thread *t = kzalloc(sizeof *t);
    if (!t) return NULL;
    strncpy_safe(t->name, name, sizeof t->name);
    t->last_cpu = -1;
    return t;
}

static bool alloc_kernel_stack(struct thread *t) {
    t->kstack_phys = pmm_alloc_pages(KERNEL_STACK_PAGES);
    if (!t->kstack_phys) return false;
    /* Sifirla: eski icerik (orn. biten bir programin kodu) sizmasin. Ayrica QEMU
     * gibi emulatorler eski kod sayfasina yapilan her yazmayi yavas yoldan gecirir. */
    memset(phys_to_virt(t->kstack_phys), 0, KERNEL_STACK_PAGES * PAGE_SIZE);
    t->kstack_top = (uint64_t)phys_to_virt(t->kstack_phys) + KERNEL_STACK_PAGES * PAGE_SIZE;
    return true;
}

static void publish(struct thread *t) {
    spin_lock_irqsave(&sched_lock);
    t->tid = next_tid++;
    t->all_next = all_threads;
    all_threads = t;
    ready_push(t);
    kick_idle_cpu();
    spin_unlock_irqrestore(&sched_lock);
}

/* Cekirdek gorevleri buradan baslar: fonksiyon donerse gorev biter. */
static void kernel_thread_start(void (*fn)(void *), void *arg) {
    interrupts_enable();
    fn(arg);
    thread_exit();
}

struct thread *thread_create_kernel(const char *name, void (*fn)(void *), void *arg) {
    struct thread *t = thread_alloc(name);
    if (!t) return NULL;
    if (!alloc_kernel_stack(t)) { kfree(t); return NULL; }

    /* Gorev hic calismamis gibi davranmak icin yiginin tepesine sahte bir
     * "kesme cercevesi" koyuyoruz: ilk kez secildiginde iretq onu yukleyecek. */
    struct regs *r = (struct regs *)(t->kstack_top - sizeof(struct regs));
    memset(r, 0, sizeof *r);
    r->rip    = (uint64_t)kernel_thread_start;
    r->rdi    = (uint64_t)fn;
    r->rsi    = (uint64_t)arg;
    r->cs     = GDT_KERNEL_CODE;
    r->ss     = GDT_KERNEL_DATA;
    r->rflags = 0x202;                         /* kesmeler acik */
    r->rsp    = t->kstack_top - 8;             /* "call" edilmis gibi hizali */
    t->regs   = r;
    publish(t);
    return t;
}

struct thread *thread_create_user(struct process *p, const char *name, uint64_t entry, uint64_t user_rsp,
                                  const uint64_t args[3]) {
    struct thread *t = thread_alloc(name);
    if (!t) return NULL;
    if (!alloc_kernel_stack(t)) { kfree(t); return NULL; }
    t->proc = p;
    /* Temiz FPU durumu: x87 kontrol sozcugu 0x37F, SSE MXCSR 0x1F80 (tum hatalar maskeli). */
    t->fpu = (uint8_t *)(((uint64_t)t->fpu_area + 15) & ~15ull);
    t->fpu[0] = 0x7F; t->fpu[1] = 0x03;
    t->fpu[24] = 0x80; t->fpu[25] = 0x1F;

    struct regs *r = (struct regs *)(t->kstack_top - sizeof(struct regs));
    memset(r, 0, sizeof *r);
    r->rip    = entry;
    r->cs     = GDT_USER_CODE;                 /* halka 3: kullanici modu */
    r->ss     = GDT_USER_DATA;
    r->rflags = 0x202;
    r->rsp    = user_rsp;
    if (args) { r->rdi = args[0]; r->rsi = args[1]; r->rdx = args[2]; }
    t->regs   = r;
    publish(t);
    return t;
}

static void thread_free(struct thread *t) {
    if (t->kstack_phys) pmm_free_pages(t->kstack_phys, KERNEL_STACK_PAGES);
    kfree(t);
}

/* ---- Gorev degistirme ---- */

struct regs *schedule(struct regs *r) {
    struct cpu *c = this_cpu();
    struct thread *cur = c->current;

    spin_lock(&sched_lock);
    cur->regs = r;
    c->handoff_pending = false;
    wake_sleepers();
    struct thread *next = ready_pop();
    /* Kuyrukta hala is varsa bos bir cekirdegi uyandir. (Daha once gonderilen bir
     * uyandirma, o cekirdek baska is aldigi icin bosa gitmis olabilir.) */
    if (ready_head) kick_idle_cpu();

    if (!next) {
        /* Baska is yok: mevcut gorev hala calisabiliyorsa devam etsin. */
        if (cur->state == THREAD_RUNNING || cur->state == THREAD_READY) {
            cur->state = THREAD_RUNNING;
            spin_unlock(&sched_lock);
            c->slice_left = TIME_SLICE_MS;
            return r;
        }
        next = c->idle;
    }

    if (cur->state == THREAD_RUNNING) cur->state = THREAD_READY;
    /* Kayan nokta / SSE yazmaclari: cekirdek bunlara dokunmadigi icin kullanici
     * programinin degerleri hala yazmaclarda duruyor. Eskisini kaydet, yenisini yukle. */
    if (cur->fpu) fpu_save(cur->fpu);
    if (next->fpu) fpu_restore(next->fpu);
    /* Eski gorevi hemen kuyruga koyamayiz: hala onun yigininda calisiyoruz ve
     * baska bir cekirdek onu alip ayni yigini kullanmaya baslayabilir. Bu yuzden
     * "prev" olarak isaretliyoruz; yeni yigina gecince sched_after_switch() koyacak. */
    c->prev = cur;
    next->state = THREAD_RUNNING;
    next->on_cpu = true;
    next->last_cpu = (int)c->id;
    c->current = next;
    /* Devirle uyanan gorev yeni bir dilim almaz, uyandiranin kalanini kullanir.
     * Yoksa birbirini surekli uyandiran iki gorev hic kesilmez ve digerlerini ac birakir. */
    bool donated = next->donated;
    next->donated = false;
    spin_unlock(&sched_lock);

    if (!donated) c->slice_left = TIME_SLICE_MS;
    if (next->kstack_top) tss_set_kernel_stack(next->kstack_top);
    uint64_t cr3 = next->proc ? next->proc->cr3 : vmm_kernel_cr3();
    if (read_cr3() != cr3) write_cr3(cr3);
    return next->regs;
}

void sched_after_switch(void) {
    struct cpu *c = this_cpu();
    struct thread *p = c->prev;
    if (!p) return;
    c->prev = NULL;

    struct thread *dead = NULL;
    spin_lock(&sched_lock);
    p->on_cpu = false;
    if (!p->idle) {
        switch (p->state) {
        case THREAD_READY:    ready_push(p); kick_idle_cpu(); break;
        case THREAD_SLEEPING: sleep_insert(p); break;
        case THREAD_DEAD:     all_remove(p); dead = p; break;
        default: break;                         /* BLOCKED: uyandiran kuyruga koyacak */
        }
    }
    spin_unlock(&sched_lock);

    if (dead) {
        /* Artik baska bir gorevin yigininda ve adres alanindayiz: guvenle silebiliriz. */
        if (dead->proc) process_thread_exited(dead->proc);
        thread_free(dead);
    }
}

struct regs *sched_tick(struct regs *r) {
    struct cpu *c = this_cpu();
    c->ticks++;
    if (c->id == 0) { timer_tick(); ipc_timer_tick(timer_ticks()); }
    if (!running || !c->current) return r;

    struct thread *cur = c->current;
    if (cur->idle) {
        c->idle_ticks++;
        /* Bos cekirdek: yapilacak is cikti mi? (kilitsiz hizli kontrol) */
        if (ready_head || (sleep_head && sleep_head->wake_at <= timer_ticks())) return schedule(r);
        return r;
    }
    cur->cpu_ticks++;
    if (c->slice_left == 0 || --c->slice_left == 0) return schedule(r);
    return r;
}

static struct regs *on_yield(struct regs *r) { return schedule(r); }
static struct regs *on_resched(struct regs *r) {
    if (!this_cpu()->current || !this_cpu()->current->idle) return r;
    this_cpu()->kicks_got++;
    return schedule(r);
}
static struct regs *on_timer(struct regs *r) { return sched_tick(r); }

struct regs *sched_exit_current(struct regs *r) {
    this_cpu()->current->state = THREAD_DEAD;
    return schedule(r);
}

/* ---- Gorevlerin kullandigi fonksiyonlar ---- */

struct thread *thread_current(void) { return this_cpu()->current; }

bool sched_can_sleep(void) {
    if (!running || !interrupts_enabled()) return false;
    struct thread *t = this_cpu()->current;
    return t && !t->idle;
}

void thread_yield(void) {
    __asm__ volatile ("int %0" : : "i"(VEC_YIELD) : "memory");
}

void thread_sleep_ms(uint64_t ms) {
    uint64_t flags;
    __asm__ volatile ("pushfq; pop %0; cli" : "=r"(flags) : : "memory");
    struct thread *t = this_cpu()->current;
    t->wake_at = timer_ticks() + ms;
    t->state = THREAD_SLEEPING;
    thread_yield();
    if (flags & (1 << 9)) interrupts_enable();
}

void thread_exit(void) {
    interrupts_disable();
    this_cpu()->current->state = THREAD_DEAD;
    thread_yield();
    panic("Ölü görev tekrar çalıştı");
}

bool thread_killed(void) {
    struct thread *t = this_cpu()->current;
    return t && t->proc && __atomic_load_n(&t->proc->killed, __ATOMIC_SEQ_CST);
}

void sched_interrupt(struct thread *t) {
    uint64_t f = irq_save();
    spin_lock(&sched_lock);
    if (t->state == THREAD_BLOCKED) {
        if (t->on_cpu) t->state = THREAD_READY;
        else { ready_push(t); kick_idle_cpu(); }
    } else if (t->state == THREAD_SLEEPING) {
        t->wake_at = 0;                               /* after_switch onu listenin basina koyar */
        if (!t->on_cpu) {
            for (struct thread **pp = &sleep_head; *pp; pp = &(*pp)->next)
                if (*pp == t) { *pp = t->next; break; }
            ready_push(t); kick_idle_cpu();
        }
    }
    spin_unlock(&sched_lock);
    irq_restore(f);
}

void thread_prepare_block(void) {
    uint64_t f = irq_save();
    spin_lock(&sched_lock);
    /* Durdurulan surec beklemeye girmesin (process_kill bayragi sched_lock'tan
     * once koyar: ya biz bayragi goruruz ya da o bizi BLOCKED gorup uyandirir). */
    if (!thread_killed()) this_cpu()->current->state = THREAD_BLOCKED;
    spin_unlock(&sched_lock);
    irq_restore(f);
}

void thread_unblock(struct thread *t) {
    uint64_t f = irq_save();
    spin_lock(&sched_lock);
    if (t->state == THREAD_BLOCKED) {
        if (t->on_cpu) t->state = THREAD_READY;    /* henuz birakilmadi: after_switch kuyruga koyar */
        else if (this_cpu()->current && this_cpu()->current->handoff) {
            /* Uyandiran gorev hemen bekleyecek (istek/cevap): uyanani baska
             * cekirdege gondermek yerine bu cekirdekte siradaki yap. Cekirdekler
             * arasi uyandirma (IPI) ve onbellek kaybi olmaz. */
            ready_push_front(t);
            t->donated = true;
            this_cpu()->handoff_pending = true;
        }
        else { ready_push(t); kick_idle_cpu(); }
    }
    spin_unlock(&sched_lock);
    irq_restore(f);
}

void sched_handoff_finish(void) {
    uint64_t f = irq_save();
    struct cpu *c = this_cpu();
    if (c->handoff_pending) {
        c->handoff_pending = false;
        spin_lock(&sched_lock);
        if (ready_head) kick_idle_cpu();
        spin_unlock(&sched_lock);
    }
    irq_restore(f);
}

/* ---- Baslatma ---- */

void sched_init(void) {
    interrupt_register(VEC_TIMER, on_timer);
    interrupt_register(VEC_YIELD, on_yield);
    interrupt_register(VEC_RESCHED, on_resched);
}

void sched_start_cpu(void) {
    struct cpu *c = this_cpu();
    struct thread *idle = thread_alloc("boşta");
    if (!idle) panic("Boş görev oluşturulamadı");
    idle->idle = true;
    idle->state = THREAD_RUNNING;
    idle->on_cpu = true;
    idle->last_cpu = (int)c->id;

    spin_lock_irqsave(&sched_lock);
    idle->tid = next_tid++;
    idle->all_next = all_threads;
    all_threads = idle;
    spin_unlock_irqrestore(&sched_lock);

    c->idle = c->current = idle;
    c->slice_left = TIME_SLICE_MS;
    running = true;
    lapic_timer_start();

    for (;;) cpu_wait();             /* is gelene kadar uyu */
}

/* ---- Bilgi ---- */

const char *thread_state_name(enum thread_state s) {
    switch (s) {
    case THREAD_READY:    return "hazır";
    case THREAD_RUNNING:  return "çalışıyor";
    case THREAD_SLEEPING: return "uyuyor";
    case THREAD_BLOCKED:  return "bekliyor";
    case THREAD_DEAD:     return "bitti";
    }
    return "?";
}

size_t sched_snapshot(struct thread_info *out, size_t max) {
    size_t n = 0;
    spin_lock_irqsave(&sched_lock);
    for (struct thread *t = all_threads; t && n < max; t = t->all_next, n++) {
        out[n] = (struct thread_info){
            .tid = t->tid, .pid = t->proc ? t->proc->pid : 0, .cpu_ticks = t->cpu_ticks,
            .state = t->state, .cpu = t->last_cpu, .idle = t->idle,
        };
        strncpy_safe(out[n].name, t->name, sizeof out[n].name);
    }
    spin_unlock_irqrestore(&sched_lock);
    return n;
}

/* ---- Bekleme kuyruklari ---- */

void waitq_wake_one(struct waitq *wq);

void waitq_sleep(struct waitq *wq, void *lock_ptr) {
    spinlock_t *lock = lock_ptr;
    struct thread *t = this_cpu()->current;
    t->wait_next = NULL;
    if (wq->tail) wq->tail->wait_next = t; else wq->head = t;
    wq->tail = t;

    /* Kilit hala bizde iken "bekliyor" oluyoruz: uyandiran ancak kilidi
     * aldiktan sonra bizi gorebilir, bu yuzden uyandirma kaybolmaz. */
    thread_prepare_block();
    spin_unlock(lock);
    thread_yield();                 /* kesmeler kapali; int ile yine de calisir */
    spin_lock(lock);
    /* Uyandiran bizi kuyruktan cikarmadiysa (orn. surec durduruldugu icin
     * uyandik) kendimiz cikalim: kuyrukta olu gorev kalmasin. */
    struct thread *prev = NULL;
    bool found = false;
    for (struct thread *x = wq->head; x; prev = x, x = x->wait_next) {
        if (x != t) continue;
        if (prev) prev->wait_next = x->wait_next; else wq->head = x->wait_next;
        if (wq->tail == x) wq->tail = prev;
        x->wait_next = NULL;
        found = true;
        break;
    }
    /* Uyandirma bize geldi ama surecimiz kapaniyor: uyandirmayi siradakine aktar,
     * yoksa ayni kuyrukta bekleyen baska bir gorev bosuna bekler. */
    if (!found && thread_killed()) waitq_wake_one(wq);
}

static struct thread *waitq_pop(struct waitq *wq) {
    struct thread *t = wq->head;
    if (t) { wq->head = t->wait_next; if (!wq->head) wq->tail = NULL; t->wait_next = NULL; }
    return t;
}

void waitq_wake_one(struct waitq *wq) {
    struct thread *t = waitq_pop(wq);
    if (t) thread_unblock(t);
}

void waitq_wake_all(struct waitq *wq) {
    struct thread *t;
    while ((t = waitq_pop(wq))) thread_unblock(t);
}

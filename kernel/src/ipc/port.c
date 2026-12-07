#include <ipc.h>
#include <sched.h>
#include <process.h>
#include <heap.h>
#include <smp.h>
#include <cpu.h>
#include <string.h>
#include <panic.h>
#include <pyos/syscalls.h>
#include <memobj.h>
#include <timer.h>

#define PORT_QUEUE_MAX 64

struct msg_node {
    struct msg_node *next;
    struct ipc_msg   msg;
    struct port     *cap_port;       /* yoldaki tutamaklar (gonderme hakki olarak) */
    struct port     *reply_port;
    struct memobj   *cap_mem;        /* ya da yoldaki bellek nesnesi */
};

struct port {
    spinlock_t       lock;
    int              refs;           /* tutamaklar + yoldaki mesajlar + kesme baglantisi */
    int              send_rights;    /* gonderebilecek kac tutamak var (yoldakiler dahil) */
    bool             dead;           /* sahibi (alma hakki) kapandi */
    bool             irq_bound;
    uint32_t         irq_pending;    /* bekleyen kesmeler (bit = IRQ numarasi) */
    int              timer_slot;     /* kurulu zamanlayici yuvasi + 1 (0 = yok) */
    uint32_t         timer_pending;  /* dolup henuz okunmamis zamanlayici sayisi */
    struct msg_node *head, *tail;
    uint32_t         count;
    struct waitq     receivers, senders;
};

struct handle_table kernel_handles;
static struct port *bootstrap_port;      /* isim sunucusunun portu */

/* ---- Referans sayma ---- */

static void port_ref(struct port *p) { __atomic_add_fetch(&p->refs, 1, __ATOMIC_ACQ_REL); }

static void port_unref(struct port *p) {
    if (__atomic_sub_fetch(&p->refs, 1, __ATOMIC_ACQ_REL) == 0) kfree(p);
}

static void send_right_add(struct port *p) { __atomic_add_fetch(&p->send_rights, 1, __ATOMIC_ACQ_REL); }

static void send_right_drop(struct port *p) {
    if (__atomic_sub_fetch(&p->send_rights, 1, __ATOMIC_ACQ_REL) == 0) {
        /* Artik kimse gonderemez: bekleyen alicilara "karsi taraf yok" de. */
        uint64_t f = irq_save();
        spin_lock(&p->lock);
        waitq_wake_all(&p->receivers);
        spin_unlock(&p->lock);
        irq_restore(f);
    }
}

/* Yoldaki bir mesajin tasidigi haklari birak. */
static void release_node_caps(struct msg_node *n) {
    if (n->cap_port)   { send_right_drop(n->cap_port);   port_unref(n->cap_port); }
    if (n->reply_port) { send_right_drop(n->reply_port); port_unref(n->reply_port); }
    if (n->cap_mem)    memobj_unref(n->cap_mem);
}

static struct port *port_new(void) {
    struct port *p = kzalloc(sizeof *p);
    if (p) p->refs = 1;
    return p;
}

/* Alma hakki kapandi: port olur, bekleyen mesajlar silinir, herkes uyandirilir. */
static void port_kill(struct port *p) {
    uint64_t f = irq_save();
    spin_lock(&p->lock);
    p->dead = true;
    struct msg_node *list = p->head;
    p->head = p->tail = NULL;
    p->count = 0;
    waitq_wake_all(&p->receivers);
    waitq_wake_all(&p->senders);
    spin_unlock(&p->lock);
    irq_restore(f);

    while (list) {                       /* kilidi biraktiktan sonra (baska portlara dokunuyoruz) */
        struct msg_node *n = list;
        list = n->next;
        release_node_caps(n);
        kfree(n);
    }
}

/* ---- Tutamak tablolari ---- */

struct handle_table *ipc_current_table(void) {
    struct thread *t = thread_current();
    return (t && t->proc) ? &t->proc->handles : &kernel_handles;
}

static int table_insert(struct handle_table *ht, struct port *p, uint8_t rights) {
    uint64_t f = irq_save();
    spin_lock(&ht->lock);
    for (int i = 0; i < IPC_MAX_HANDLES; i++) {
        if (!ht->slots[i].port && !ht->slots[i].mem) {
            ht->slots[i] = (struct handle){ p, NULL, rights };
            spin_unlock(&ht->lock);
            irq_restore(f);
            return i;
        }
    }
    spin_unlock(&ht->lock);
    irq_restore(f);
    return -E_MFILE;
}

/* Tutamagin gosterdigi portu (bir referansla) dondurur. */
static struct port *table_get(struct handle_table *ht, int h, uint8_t need, uint8_t *rights_out) {
    if (h < 0 || h >= IPC_MAX_HANDLES) return NULL;
    struct port *p = NULL;
    uint64_t f = irq_save();
    spin_lock(&ht->lock);
    struct handle *s = &ht->slots[h];
    if (s->port && (s->rights & need)) {
        p = s->port;
        port_ref(p);
        if (rights_out) *rights_out = s->rights;
    }
    spin_unlock(&ht->lock);
    irq_restore(f);
    return p;
}

int ipc_port_create(struct handle_table *ht) {
    struct port *p = port_new();
    if (!p) return -E_NOMEM;
    int h = table_insert(ht, p, RIGHT_RECV);
    if (h < 0) port_unref(p);
    return h;
}

int ipc_close(struct handle_table *ht, int h) {
    if (h < 0 || h >= IPC_MAX_HANDLES) return -E_BADF;
    uint64_t f = irq_save();
    spin_lock(&ht->lock);
    struct handle s = ht->slots[h];
    ht->slots[h] = (struct handle){ 0 };
    spin_unlock(&ht->lock);
    irq_restore(f);
    if (s.mem) { memobj_unref(s.mem); return 0; }
    if (!s.port) return -E_BADF;

    if (s.rights & RIGHT_RECV) port_kill(s.port);
    if (s.rights & RIGHT_SEND) send_right_drop(s.port);
    port_unref(s.port);
    return 0;
}

void ipc_close_all(struct handle_table *ht) {
    for (int i = 0; i < IPC_MAX_HANDLES; i++) ipc_close(ht, i);
}

int ipc_handle_count(struct handle_table *ht) {
    int n = 0;
    for (int i = 0; i < IPC_MAX_HANDLES; i++) if (ht->slots[i].port || ht->slots[i].mem) n++;
    return n;
}

int ipc_mem_insert(struct handle_table *ht, struct memobj *m) {
    uint64_t f = irq_save();
    spin_lock(&ht->lock);
    for (int i = 0; i < IPC_MAX_HANDLES; i++) {
        if (!ht->slots[i].port && !ht->slots[i].mem) {
            ht->slots[i] = (struct handle){ NULL, m, 0 };
            spin_unlock(&ht->lock);
            irq_restore(f);
            return i;
        }
    }
    spin_unlock(&ht->lock);
    irq_restore(f);
    return -E_MFILE;
}

struct memobj *ipc_mem_get(struct handle_table *ht, int h) {
    if (h < 0 || h >= IPC_MAX_HANDLES) return NULL;
    uint64_t f = irq_save();
    spin_lock(&ht->lock);
    struct memobj *m = ht->slots[h].mem;
    if (m) memobj_ref(m);
    spin_unlock(&ht->lock);
    irq_restore(f);
    return m;
}

int ipc_port_alive(struct handle_table *ht, int h) {
    struct port *p = table_get(ht, h, RIGHT_SEND | RIGHT_RECV, NULL);
    if (!p) return -E_BADF;
    int alive = !p->dead;
    port_unref(p);
    return alive;
}

/* Mesajla devredilecek tutamagi coz: gonderme hakki "yolda" sayilir. */
static int take_cap(struct handle_table *ht, int h, struct port **out) {
    *out = NULL;
    if (h == IPC_NO_HANDLE) return 0;
    struct port *p = table_get(ht, h, RIGHT_SEND | RIGHT_RECV, NULL);
    if (!p) return -E_BADF;
    send_right_add(p);
    *out = p;
    return 0;
}

/* ---- Gonderme ve alma ---- */

int ipc_send(struct handle_table *ht, int h, struct ipc_msg *msg, int flags, uint64_t sender) {
    struct port *p = table_get(ht, h, RIGHT_SEND | RIGHT_RECV, NULL);
    if (!p) return -E_BADF;
    if (msg->length > IPC_DATA_MAX) { port_unref(p); return -E_INVAL; }

    struct msg_node *n = kmalloc(sizeof *n);
    if (!n) { port_unref(p); return -E_NOMEM; }
    n->next = NULL;
    n->msg = *msg;
    n->msg.sender = sender;
    n->cap_port = n->reply_port = NULL;
    n->cap_mem = NULL;
    int err = 0;
    if (msg->cap != IPC_NO_HANDLE && (n->cap_mem = ipc_mem_get(ht, msg->cap))) { /* bellek nesnesi */ }
    else err = take_cap(ht, msg->cap, &n->cap_port);
    if (!err) err = take_cap(ht, msg->reply, &n->reply_port);
    if (err) { release_node_caps(n); kfree(n); port_unref(p); return err; }

    uint64_t f = irq_save();
    spin_lock(&p->lock);
    while (!p->dead && p->count >= PORT_QUEUE_MAX) {      /* kuyruk dolu: yer acilmasini bekle */
        if (flags & IPC_NONBLOCK) { err = -E_AGAIN; break; }
        if (thread_killed()) { err = -E_INTR; break; }
        waitq_sleep(&p->senders, &p->lock);
    }
    if (!err && p->dead) err = -E_PIPE;
    if (!err) {
        if (p->tail) p->tail->next = n; else p->head = n;
        p->tail = n;
        p->count++;
        waitq_wake_one(&p->receivers);
    }
    spin_unlock(&p->lock);
    irq_restore(f);

    if (err) { release_node_caps(n); kfree(n); }
    port_unref(p);
    return err;
}

/* Yoldaki hakki alicinin tablosuna yerlestir. */
static int install_cap(struct handle_table *ht, struct port *p) {
    if (!p) return IPC_NO_HANDLE;
    int h = table_insert(ht, p, RIGHT_SEND);    /* referans ve gonderme hakki tutamaga gecer */
    if (h < 0) { send_right_drop(p); port_unref(p); return IPC_NO_HANDLE; }
    return h;
}

int ipc_recv(struct handle_table *ht, int h, struct ipc_msg *out, int flags) {
    struct port *p = table_get(ht, h, RIGHT_RECV, NULL);
    if (!p) return -E_BADF;

    int err = 0;
    struct msg_node *n = NULL;
    uint64_t f = irq_save();
    spin_lock(&p->lock);
    for (;;) {
        if (p->irq_pending) {                           /* kesmeler her seyden once */
            int irq = __builtin_ctz(p->irq_pending);
            p->irq_pending &= ~(1u << irq);
            memset(out, 0, sizeof *out);
            out->type = IPC_TYPE_IRQ;
            out->arg[0] = irq;
            out->cap = out->reply = IPC_NO_HANDLE;
            break;
        }
        if (p->timer_pending) {                         /* zamanlayici doldu */
            memset(out, 0, sizeof *out);
            out->type = IPC_TYPE_TIMER;
            out->arg[0] = p->timer_pending;
            out->cap = out->reply = IPC_NO_HANDLE;
            p->timer_pending = 0;
            break;
        }
        if (p->head) {
            n = p->head;
            p->head = n->next;
            if (!p->head) p->tail = NULL;
            p->count--;
            waitq_wake_one(&p->senders);
            break;
        }
        if (p->dead || (__atomic_load_n(&p->send_rights, __ATOMIC_ACQUIRE) == 0 && !p->irq_bound && !p->timer_slot)) {
            err = -E_PIPE; break;                        /* hic mesaj gelmeyecek */
        }
        if (flags & IPC_NONBLOCK) { err = -E_AGAIN; break; }
        if (thread_killed()) { err = -E_INTR; break; }
        waitq_sleep(&p->receivers, &p->lock);
    }
    spin_unlock(&p->lock);
    irq_restore(f);

    if (n) {
        *out = n->msg;
        if (n->cap_mem) {
            int mh = ipc_mem_insert(ht, n->cap_mem);
            if (mh < 0) memobj_unref(n->cap_mem);
            out->cap = mh < 0 ? IPC_NO_HANDLE : mh;
        } else {
            out->cap = install_cap(ht, n->cap_port);
        }
        out->reply = install_cap(ht, n->reply_port);
        kfree(n);
    }
    port_unref(p);
    return err;
}

/* ---- Istek / cevap ---- */

static int send_handoff(struct handle_table *ht, int h, struct ipc_msg *msg, uint64_t sender) {
    struct thread *t = thread_current();
    t->handoff = true;
    int err = ipc_send(ht, h, msg, 0, sender);
    t->handoff = false;
    return err;
}

int ipc_call(struct handle_table *ht, int h, struct ipc_msg *msg, int reply_h, uint64_t sender) {
    msg->reply = reply_h;
    int err = send_handoff(ht, h, msg, sender);
    if (!err) err = ipc_recv(ht, reply_h, msg, 0);
    sched_handoff_finish();
    return err;
}

int ipc_reply_wait(struct handle_table *ht, int reply_h, struct ipc_msg *msg, int recv_h, uint64_t sender) {
    if (reply_h >= 0) {
        msg->reply = IPC_NO_HANDLE;
        send_handoff(ht, reply_h, msg, sender);   /* istemci gittiyse cevap hatasi onemsiz */
        ipc_close(ht, reply_h);
    }
    int err = ipc_recv(ht, recv_h, msg, 0);
    sched_handoff_finish();
    return err;
}

/* ---- Isim sunucusu baglantisi ---- */

void ipc_give_bootstrap(struct handle_table *ht, bool receive_right) {
    port_ref(bootstrap_port);
    if (!receive_right) send_right_add(bootstrap_port);
    uint64_t f = irq_save();
    spin_lock(&ht->lock);
    if (ht->slots[BOOTSTRAP_HANDLE].port) panic("bootstrap tutamağı dolu");
    ht->slots[BOOTSTRAP_HANDLE] = (struct handle){ bootstrap_port, NULL, receive_right ? RIGHT_RECV : RIGHT_SEND };
    spin_unlock(&ht->lock);
    irq_restore(f);
}

void ipc_init(void) {
    bootstrap_port = port_new();
    if (!bootstrap_port) panic("bootstrap portu oluşturulamadı");
    ipc_give_bootstrap(&kernel_handles, false);
}

/* ---- Donanim kesmeleri -> port ----
 * 0-15: eski ISA kesmeleri (IRQ), 16-31: MSI yuvalari (vektor VEC_MSI_BASE + yuva). */

#include <interrupts.h>

#define IRQ_SLOTS 32

static struct port *irq_ports[IRQ_SLOTS];
static uint64_t     irq_counts[IRQ_SLOTS];
static spinlock_t   irq_lock = SPINLOCK_INIT;
static bool         irq_handler_installed[IRQ_SLOTS];
static int          msi_next;

static struct regs *on_irq(struct regs *r) {
    uint32_t idx = r->vector >= VEC_MSI_BASE ? 16 + (r->vector - VEC_MSI_BASE) : r->vector - IRQ_BASE;
    if (idx >= IRQ_SLOTS) return r;
    spin_lock(&irq_lock);
    struct port *p = irq_ports[idx];
    irq_counts[idx]++;
    if (p) {
        spin_lock(&p->lock);
        if (!p->dead) {
            p->irq_pending |= 1u << idx;            /* birden cok kesme tek bildirimde birlesir */
            waitq_wake_one(&p->receivers);
        }
        spin_unlock(&p->lock);
    }
    spin_unlock(&irq_lock);
    return r;
}

static int bind_slot(struct handle_table *ht, uint32_t idx, int h) {
    struct port *p = table_get(ht, h, RIGHT_RECV, NULL);
    if (!p) return -E_BADF;

    uint64_t f = irq_save();
    spin_lock(&irq_lock);
    struct port *old = irq_ports[idx];
    irq_ports[idx] = p;                       /* referansi baglanti tutar */
    p->irq_bound = true;
    if (old) old->irq_bound = false;
    bool install = !irq_handler_installed[idx];
    irq_handler_installed[idx] = true;
    spin_unlock(&irq_lock);
    irq_restore(f);

    if (old) port_unref(old);
    if (install) {
        if (idx < 16) irq_register((uint8_t)idx, on_irq);
        else interrupt_register((uint8_t)(VEC_MSI_BASE + idx - 16), on_irq);
    }
    return 0;
}

int ipc_irq_bind(struct handle_table *ht, uint8_t irq, int h) {
    if (irq >= 16) return -E_INVAL;
    return bind_slot(ht, irq, h);
}

int ipc_msi_alloc(void) {
    uint64_t f = irq_save();
    spin_lock(&irq_lock);
    int slot = msi_next < 16 ? 16 + msi_next++ : -E_NOMEM;
    spin_unlock(&irq_lock);
    irq_restore(f);
    return slot;
}

int ipc_msi_bind(struct handle_table *ht, int slot, int h) {
    if (slot < 16 || slot >= IRQ_SLOTS) return -E_INVAL;
    return bind_slot(ht, (uint32_t)slot, h);
}

uint64_t ipc_irq_count(uint8_t irq) { return irq < IRQ_SLOTS ? irq_counts[irq] : 0; }

/* ---- Zamanlayicilar -> port ----
 * Bir surec kendi portuna "ms milisaniye sonra (ve sonra her period ms'de bir)
 * haber ver" der. Sure dolunca porta IPC_TYPE_TIMER mesaji duser. Kesmeler gibi
 * mesaj kuyruguna yer ayirmaz: portta bir sayac artar. Her portta en fazla bir
 * zamanlayici olur; yeniden kurmak eskisini degistirir. */

#define TIMER_SLOTS 128

struct ktimer { struct port *port; uint64_t deadline, period; };
static struct ktimer timers[TIMER_SLOTS];
static spinlock_t    timer_lock = SPINLOCK_INIT;
static uint64_t      timer_next = UINT64_MAX;       /* en yakin bitis (hizli kontrol) */

static void timer_recompute(void) {
    timer_next = UINT64_MAX;
    for (int i = 0; i < TIMER_SLOTS; i++)
        if (timers[i].port && timers[i].deadline < timer_next) timer_next = timers[i].deadline;
}

/* Zamanlayici kesmesinden (0. cekirdek, her ms) cagrilir. */
void ipc_timer_tick(uint64_t now) {
    if (__atomic_load_n(&timer_next, __ATOMIC_RELAXED) > now) return;
    spin_lock(&timer_lock);
    for (int i = 0; i < TIMER_SLOTS; i++) {
        struct ktimer *t = &timers[i];
        if (!t->port || t->deadline > now) continue;
        struct port *p = t->port;
        spin_lock(&p->lock);
        if (!p->dead) { p->timer_pending++; waitq_wake_one(&p->receivers); }
        spin_unlock(&p->lock);
        if (t->period && !p->dead) t->deadline = now + t->period;
        else t->deadline = UINT64_MAX;           /* bitti: yuva ipc_timer_set'te bosaltilir */
    }
    timer_recompute();
    spin_unlock(&timer_lock);
}

/* Bitmis tek seferlik ve olu portlarin yuvalarini bosalt (kesme icinde
 * kfree yapmamak icin bu is burada, normal baglamda yapilir). */
static void timer_collect(struct port **drop, int *ndrop) {
    for (int i = 0; i < TIMER_SLOTS; i++) {
        struct ktimer *t = &timers[i];
        if (t->port && (t->deadline == UINT64_MAX || t->port->dead)) {
            t->port->timer_slot = 0;
            drop[(*ndrop)++] = t->port;
            t->port = NULL;
        }
    }
}

int ipc_timer_set(struct handle_table *ht, int h, uint64_t ms, uint64_t period) {
    struct port *p = table_get(ht, h, RIGHT_RECV, NULL);
    if (!p) return -E_BADF;
    struct port *drop[TIMER_SLOTS + 1];
    int ndrop = 0, err = 0;

    uint64_t f = irq_save();
    spin_lock(&timer_lock);
    timer_collect(drop, &ndrop);
    int slot = p->timer_slot - 1;
    if (ms == 0) {                               /* iptal */
        if (slot >= 0) { timers[slot].port = NULL; p->timer_slot = 0; drop[ndrop++] = p; }
    } else {
        if (slot < 0) {
            for (int i = 0; i < TIMER_SLOTS; i++) if (!timers[i].port) { slot = i; break; }
            if (slot < 0) err = -E_NOMEM;
            else { timers[slot].port = p; p->timer_slot = slot + 1; port_ref(p); }
        }
        if (!err) {
            timers[slot].deadline = timer_ticks() + ms;
            timers[slot].period = period;
        }
    }
    timer_recompute();
    spin_unlock(&timer_lock);
    irq_restore(f);

    for (int i = 0; i < ndrop; i++) port_unref(drop[i]);
    port_unref(p);
    return err;
}

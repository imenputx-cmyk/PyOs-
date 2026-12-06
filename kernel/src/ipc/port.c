#include <ipc.h>
#include <sched.h>
#include <process.h>
#include <heap.h>
#include <smp.h>
#include <cpu.h>
#include <string.h>
#include <panic.h>
#include <pyos/syscalls.h>

#define PORT_QUEUE_MAX 64

struct msg_node {
    struct msg_node *next;
    struct ipc_msg   msg;
    struct port     *cap_port;       /* yoldaki tutamaklar (gonderme hakki olarak) */
    struct port     *reply_port;
};

struct port {
    spinlock_t       lock;
    int              refs;           /* tutamaklar + yoldaki mesajlar + kesme baglantisi */
    int              send_rights;    /* gonderebilecek kac tutamak var (yoldakiler dahil) */
    bool             dead;           /* sahibi (alma hakki) kapandi */
    bool             irq_bound;
    uint32_t         irq_pending;    /* bekleyen kesmeler (bit = IRQ numarasi) */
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
        if (!ht->slots[i].port) {
            ht->slots[i] = (struct handle){ p, rights };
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
    for (int i = 0; i < IPC_MAX_HANDLES; i++) if (ht->slots[i].port) n++;
    return n;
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
    int err = take_cap(ht, msg->cap, &n->cap_port);
    if (!err) err = take_cap(ht, msg->reply, &n->reply_port);
    if (err) { release_node_caps(n); kfree(n); port_unref(p); return err; }

    uint64_t f = irq_save();
    spin_lock(&p->lock);
    while (!p->dead && p->count >= PORT_QUEUE_MAX) {      /* kuyruk dolu: yer acilmasini bekle */
        if (flags & IPC_NONBLOCK) { err = -E_AGAIN; break; }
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
        if (p->head) {
            n = p->head;
            p->head = n->next;
            if (!p->head) p->tail = NULL;
            p->count--;
            waitq_wake_one(&p->senders);
            break;
        }
        if (p->dead || (__atomic_load_n(&p->send_rights, __ATOMIC_ACQUIRE) == 0 && !p->irq_bound)) {
            err = -E_PIPE; break;                        /* hic mesaj gelmeyecek */
        }
        if (flags & IPC_NONBLOCK) { err = -E_AGAIN; break; }
        waitq_sleep(&p->receivers, &p->lock);
    }
    spin_unlock(&p->lock);
    irq_restore(f);

    if (n) {
        *out = n->msg;
        out->cap   = install_cap(ht, n->cap_port);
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
    ht->slots[BOOTSTRAP_HANDLE] = (struct handle){ bootstrap_port, receive_right ? RIGHT_RECV : RIGHT_SEND };
    spin_unlock(&ht->lock);
    irq_restore(f);
}

void ipc_init(void) {
    bootstrap_port = port_new();
    if (!bootstrap_port) panic("bootstrap portu oluşturulamadı");
    ipc_give_bootstrap(&kernel_handles, false);
}

/* ---- Donanim kesmeleri -> port ---- */

#include <interrupts.h>

static struct port *irq_ports[16];
static uint64_t     irq_counts[16];
static spinlock_t   irq_lock = SPINLOCK_INIT;
static bool         irq_handler_installed[16];

static struct regs *on_irq(struct regs *r) {
    uint8_t irq = r->vector - IRQ_BASE;
    spin_lock(&irq_lock);
    struct port *p = irq_ports[irq];
    irq_counts[irq]++;
    if (p) {
        spin_lock(&p->lock);
        if (!p->dead) {
            p->irq_pending |= 1u << irq;            /* birden cok kesme tek bildirimde birlesir */
            waitq_wake_one(&p->receivers);
        }
        spin_unlock(&p->lock);
    }
    spin_unlock(&irq_lock);
    return r;
}

int ipc_irq_bind(struct handle_table *ht, uint8_t irq, int h) {
    if (irq >= 16) return -E_INVAL;
    struct port *p = table_get(ht, h, RIGHT_RECV, NULL);
    if (!p) return -E_BADF;

    uint64_t f = irq_save();
    spin_lock(&irq_lock);
    struct port *old = irq_ports[irq];
    irq_ports[irq] = p;                       /* referansi baglanti tutar */
    p->irq_bound = true;
    if (old) old->irq_bound = false;
    bool install = !irq_handler_installed[irq];
    irq_handler_installed[irq] = true;
    spin_unlock(&irq_lock);
    irq_restore(f);

    if (old) port_unref(old);
    if (install) irq_register(irq, on_irq);
    return 0;
}

uint64_t ipc_irq_count(uint8_t irq) { return irq < 16 ? irq_counts[irq] : 0; }

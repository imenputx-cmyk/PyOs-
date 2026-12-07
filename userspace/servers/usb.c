/* usb - USB surucusu (xHCI). Kullanici alaninda calisir.
 *
 * xHCI, USB 1/2/3 aygitlarinin hepsini yoneten modern USB denetleyicisidir. NVMe'ye
 * benzer sekilde halkalarla (ring) konusulur:
 *  - Komut halkasi: "aygita yuva ac", "adres ver", "uc noktalari ayarla" gibi komutlar.
 *  - Olay halkasi: denetleyici sonuclari buraya yazar (komut bitti, aktarim bitti,
 *    bir porta aygit takildi/cikarildi) ve kesme gonderir.
 *  - Her uc noktanin (endpoint) kendi aktarim halkasi vardir. Is koyduktan sonra
 *    "zil" (doorbell) yazmacina yazilir.
 * Halkalardaki her kayit 16 baytlik bir TRB'dir. Her kaydin "dongu" (cycle) biti, kaydin
 * yeni mi eski mi oldugunu soyler; halka basa her dondugunde anlami tersine doner.
 *
 * Bu sunucu uc tur aygiti tanir:
 *  - Klavye (HID, onyukleme protokolu): tuslar PS/2 tarama kodlarina cevrilir ve klavye
 *    surucusune gonderilir. Boylece Turkce Q duzeni ve Ctrl+C tek yerde kalir.
 *    USB klavyeler basili tutulan tusu tekrarlamaz; tekrarlama burada yapilir.
 *  - Fare ve tablet (HID): rapor tanimi (report descriptor) okunup X, Y, tekerlek ve
 *    dugmelerin yeri bulunur. Tabletler mutlak konum verir.
 *  - USB bellek (yigin depolama, "Bulk-Only" + SCSI komutlari): ilk bos "diskN" adiyla
 *    kaydolur (pyos/block.h), yani AHCI ve NVMe diskleri gibi kullanilir.
 * Aygitlar calisirken takilip cikarilabilir. Hub (cogaltici) desteklenmez. */
#include <pyos.h>
#include <pyos/block.h>
#include <pyos/keyboard.h>

/* ================= Yazmaclar ================= */
#define CAP_CAPLENGTH  0x00
#define CAP_HCSPARAMS1 0x04
#define CAP_HCSPARAMS2 0x08
#define CAP_HCCPARAMS1 0x10
#define CAP_DBOFF      0x14
#define CAP_RTSOFF     0x18

#define OP_USBCMD      0x00
#define OP_USBSTS      0x04
#define OP_CRCR        0x18
#define OP_DCBAAP      0x30
#define OP_CONFIG      0x38
#define OP_PORTSC(p)   (0x400 + 0x10 * ((p) - 1))

#define CMD_RS     (1u << 0)
#define CMD_HCRST  (1u << 1)
#define CMD_INTE   (1u << 2)
#define STS_HCH    (1u << 0)
#define STS_EINT   (1u << 3)
#define STS_CNR    (1u << 11)

#define IR_IMAN    0x20          /* kesici 0 (runtime alaninda) */
#define IR_IMOD    0x24
#define IR_ERSTSZ  0x28
#define IR_ERSTBA  0x30
#define IR_ERDP    0x38
#define IMAN_IP    (1u << 0)
#define IMAN_IE    (1u << 1)

#define PS_CCS     (1u << 0)     /* aygit bagli */
#define PS_PED     (1u << 1)     /* port acik (yazarken 1 = kapat!) */
#define PS_PR      (1u << 4)     /* sifirla */
#define PS_LWS     (1u << 16)
#define PS_CHANGE  (0x7Fu << 17) /* degisim bitleri (1 yazarak silinir) */
#define PS_PRC     (1u << 21)
#define PS_WPR     (1u << 31)
#define PS_SPEED(v) (((v) >> 10) & 0xF)

/* ================= TRB ================= */
struct trb { uint64_t param; uint32_t status; uint32_t control; };

#define TRB_TYPE(t)  ((uint32_t)(t) << 10)
#define TRB_GET(c)   (((c) >> 10) & 0x3F)
#define TRB_CYCLE    (1u << 0)
#define TRB_TC       (1u << 1)   /* baglanti kaydi: donguyu tersine cevir */
#define TRB_ISP      (1u << 2)   /* kisa pakette olay uret */
#define TRB_CH       (1u << 4)   /* zincir: is sonraki kayitla devam ediyor */
#define TRB_IOC      (1u << 5)   /* bitince olay uret */
#define TRB_IDT      (1u << 6)   /* veri kaydin icinde */
#define TRB_DIR_IN   (1u << 16)

enum {
    T_NORMAL = 1, T_SETUP = 2, T_DATA = 3, T_STATUS = 4, T_LINK = 6,
    T_ENABLE_SLOT = 9, T_DISABLE_SLOT = 10, T_ADDRESS = 11, T_CONFIG_EP = 12, T_EVAL = 13,
    T_RESET_EP = 14, T_STOP_EP = 15, T_SET_DEQ = 16,
    T_EV_TRANSFER = 32, T_EV_CMD = 33, T_EV_PORT = 34,
};
#define CC_SUCCESS 1
#define CC_STALL   6
#define CC_SHORT   13

#define RING_TRBS  256
#define EV_TRBS    256
#define MAX_SLOTS  32
#define MAX_PORTS  32
#define MAX_FUNCS  4             /* aygit basina arayuz (klavye + fare gibi bilesik aygitlar) */
#define MAX_DISKS  4
#define MAX_CLIENTS 8
#define PAGE       4096
#define SECTOR     512

struct ring {
    struct trb *t;
    uint64_t    phys;
    uint32_t    enq, cycle;
};

enum { F_NONE, F_KBD, F_POINTER, F_STORAGE, F_HUB };

struct field { int16_t off; uint8_t size; bool sign; int32_t min, max; };   /* off < 0: yok */

struct func {
    int      kind, iface;
    uint8_t  subclass, protocol;
    uint8_t  ep_in, ep_out;      /* uc nokta adresleri (0: yok) */
    uint16_t mps_in, mps_out;
    uint8_t  interval;
    uint16_t report_len;         /* HID rapor taniminin boyu */
    struct ring ring_in, ring_out;
    uint8_t *buf;                /* rapor ya da CBW/CSW tamponu */
    uint64_t buf_phys;
    /* klavye */
    uint8_t  last[8];
    /* fare / tablet */
    uint8_t  report_id;
    bool     abs, boot;
    struct field x, y, wheel, btn[3];
    int      last_buttons;
    /* depolama */
    uint32_t tag;
    int      disk;               /* disks[] icinde, -1: yok */
};

struct usb_dev {
    bool     present, mem_ready;
    int      slot, port, speed;      /* port: ust aygittaki (kok ya da hub) port numarasi */
    int      parent, tier, root_port;/* parent: hub'in yuvasi (0: kok porta takili); tier: 1 = kok */
    uint32_t route;                  /* "yol dizisi": her hub katmani icin 4 bit port numarasi */
    int      tt_slot, tt_port;       /* yavas aygit yuksek hizli hub arkasinda: ceviricinin yeri */
    int      hub_ports;              /* hub ise port sayisi */
    uint16_t hub_change;             /* hub: bakilacak portlar (bit p = port p) */
    uint8_t  child[16];              /* hub: port -> yuva */
    uint8_t *in_ctx, *out_ctx, *buf;
    uint64_t in_phys, out_phys, buf_phys;
    struct ring ep0;
    uint16_t vendor, product;
    char     name[64];
    struct func funcs[MAX_FUNCS];
    int      nfuncs;
};

struct disk {
    int      number;             /* diskN, -1: henuz kaydolmadi */
    bool     gone;               /* aygit cikarildi */
    uint32_t gen;                /* ortam numarasi: her takilista artar (dosya sunucusu degisimi anlar) */
    struct usb_dev *dev;
    int      func;
    uint64_t sectors;            /* 512 baytlik sektor olarak */
    uint32_t ratio;              /* aygitin bir blogu kac sektor (4 KiB blok: 8) */
    char     model[48];
};

struct client {
    uint64_t pid;
    int      handle;
    uint8_t *va;                 /* blogun bir kismi yazilip okunurken kopyalamak icin */
    uint64_t size;
    uint64_t phys[256];
};

/* ================= Durum ================= */
static volatile uint8_t *cap, *op, *rt;
static volatile uint32_t *db;
static uint32_t ctx_size = 32, max_slots, max_ports;
static uint64_t *dcbaa;
static struct ring cmd_ring;
static struct trb *ev;
static uint64_t ev_phys;
static uint32_t ev_deq, ev_cycle = 1;
static int      main_port = -1;
static bool     have_irq;
static struct usb_dev devs[MAX_SLOTS + 1];   /* yuva numarasiyla */
static int      port_dev[MAX_PORTS + 1];      /* port -> yuva (0: bos) */
static uint32_t port_changed;                 /* bit: bakilacak portlar */
static struct disk disks[MAX_DISKS];
static int      disk_count;
static struct client clients[MAX_CLIENTS];

/* Disk numarasi almadan once beklenecek suruculer ("ahci-hazir" gibi) */
static char   **wait_names;
static int      wait_count;
static long     wait_until_ms;
static bool     storage_announced;

static inline uint32_t rd32(volatile uint8_t *b, uint32_t off)             { return *(volatile uint32_t *)(b + off); }
static inline void     wr32(volatile uint8_t *b, uint32_t off, uint32_t v) { *(volatile uint32_t *)(b + off) = v; }
static inline void     wr64(volatile uint8_t *b, uint32_t off, uint64_t v) {
    wr32(b, off, (uint32_t)v); wr32(b, off + 4, (uint32_t)(v >> 32));   /* once alt yari */
}

/* ================= DMA bellegi =================
 * 64 KiB'lik fiziksel olarak bitisik parcalardan sirayla dagitilir. 4 KiB'tan kucuk
 * nesneler sayfa sinirini asmaz (xHCI bunu ister). Bellek geri verilmez: aygit
 * cikarilinca yuvasi, sonra ayni yuvaya gelen aygit tarafindan yeniden kullanilir. */
static uint8_t *pool;
static uint64_t pool_phys;
static size_t   pool_used, pool_size;

static void *dma_alloc(size_t size, uint64_t *phys) {
    size = (size + 63) & ~(size_t)63;
    size_t off = pool_used;
    if (size > PAGE || (off % PAGE) + size > PAGE) off = (off + PAGE - 1) & ~(size_t)(PAGE - 1);
    if (!pool || off + size > pool_size) {
        size_t n = size > 0x10000 ? (size + PAGE - 1) & ~(size_t)(PAGE - 1) : 0x10000;
        int h = mem_create(n, MEM_CONTIGUOUS);
        if (h < 0) return NULL;
        uint8_t *va = mem_map(h);
        long ph = mem_phys(h, 0);
        if ((long)va < 0 || ph < 0) return NULL;
        pool = va; pool_phys = (uint64_t)ph; pool_size = n; off = 0;
    }
    pool_used = off + size;
    memset(pool + off, 0, size);
    *phys = pool_phys + off;
    return pool + off;
}

/* ================= Halkalar ================= */
static bool ring_alloc(struct ring *r) {
    if (!r->t && !(r->t = dma_alloc(RING_TRBS * sizeof(struct trb), &r->phys))) return false;
    memset(r->t, 0, RING_TRBS * sizeof(struct trb));
    r->enq = 0; r->cycle = 1;
    struct trb *l = &r->t[RING_TRBS - 1];        /* son kayit: basa baglanti */
    l->param = r->phys;
    l->control = TRB_TYPE(T_LINK) | TRB_TC;
    return true;
}

/* Bir isi (TD: bir ya da birkac zincirli kayit) halkaya koy. Ilk kaydin dongu biti en
 * son yazilir: denetleyici yarim kalmis bir isi okumaya baslamasin. Kayitlarin fiziksel
 * adresleri addrs[]'e yazilir. */
static void ring_put(struct ring *r, const struct trb *items, int n, uint64_t *addrs) {
    volatile struct trb *first = NULL;
    uint32_t first_ctl = 0;
    for (int i = 0; i < n; i++) {
        volatile struct trb *t = &r->t[r->enq];
        if (addrs) addrs[i] = r->phys + r->enq * sizeof(struct trb);
        t->param = items[i].param;
        t->status = items[i].status;
        uint32_t ctl = (items[i].control & ~TRB_CYCLE) | r->cycle;
        if (i == 0) { first = t; first_ctl = ctl; t->control = ctl ^ TRB_CYCLE; }
        else t->control = ctl;
        if (++r->enq == RING_TRBS - 1) {          /* baglanti kaydina geldik */
            volatile struct trb *l = &r->t[RING_TRBS - 1];
            l->control = TRB_TYPE(T_LINK) | TRB_TC | (items[i].control & TRB_CH) | r->cycle;
            r->enq = 0; r->cycle ^= 1;
        }
    }
    __sync_synchronize();
    first->control = first_ctl;
    __sync_synchronize();
}

/* ================= Bekleme =================
 * Komut ve aktarimlar beklenirken baska istekler (disk okuma gibi) de gelebilir;
 * onlar "stash"te bekletilir, is bitince sirayla cevaplanir. */
static struct ipc_msg stash[16];
static int    stash_n;
static bool   in_wait;
static uint64_t cur_period;
static int    repeat_code = -1;          /* tekrarlanacak tus (tarama kodu), -1: yok */
static long   repeat_next;

static void update_timer(void) {
    uint64_t p = 0;
    if (in_wait || !have_irq) p = 10;
    else if (repeat_code >= 0 || (wait_count && !storage_announced)) p = 30;
    if (p == cur_period) return;
    timer_set(main_port, p, p);
    cur_period = p;
}

static struct { uint64_t ptr; bool done; uint32_t cc, slot; } cmdw;
static struct {
    bool     active, done, short_seen;
    int      slot, dci, n;
    uint64_t addrs[24];
    uint32_t lens[24];
    uint32_t cc, actual;
} xw;

static void handle_event(const struct trb *e);

static void process_events(void) {
    bool any = false;
    wr32(op, OP_USBSTS, STS_EINT);
    wr32(rt, IR_IMAN, IMAN_IP | IMAN_IE);
    for (;;) {
        volatile struct trb *e = &ev[ev_deq];
        uint32_t c = e->control;
        if ((c & TRB_CYCLE) != ev_cycle) break;
        __sync_synchronize();
        struct trb copy = { e->param, e->status, c };
        if (++ev_deq == EV_TRBS) { ev_deq = 0; ev_cycle ^= 1; }
        any = true;
        handle_event(&copy);
    }
    if (any) wr64(rt, IR_ERDP, (ev_phys + ev_deq * sizeof(struct trb)) | 8);
}

static void tick(void);

static bool wait_for(volatile bool *flag, int timeout_ms) {
    long end = uptime_ms() + timeout_ms;
    bool ok = false;
    for (int spin = 0; ; spin++) {
        process_events();
        if (*flag) { ok = true; break; }
        if (uptime_ms() > end) break;
        if (spin < 30) { yield(); continue; }
        if (!in_wait) { in_wait = true; update_timer(); }
        struct ipc_msg m;
        if (port_recv(main_port, &m) < 0) continue;
        if (m.type == IPC_TYPE_IRQ) continue;
        if (m.type == IPC_TYPE_TIMER) { tick(); continue; }
        if (stash_n < (int)(sizeof stash / sizeof stash[0])) stash[stash_n++] = m;
        else {                                   /* cok fazla bekleyen istek */
            struct ipc_msg r; msg_init(&r, m.type); r.arg[0] = -E_AGAIN; ipc_reply(&m, &r);
            if (m.cap >= 0) handle_close(m.cap);
        }
    }
    if (in_wait) { in_wait = false; update_timer(); }
    return ok;
}

static int command(uint64_t param, uint32_t control, uint32_t *slot_out) {
    struct trb t = { param, 0, control };
    cmdw.done = false;
    ring_put(&cmd_ring, &t, 1, &cmdw.ptr);
    db[0] = 0;
    if (!wait_for(&cmdw.done, 3000)) return -E_TIMEDOUT;
    if (slot_out) *slot_out = cmdw.slot;
    return cmdw.cc == CC_SUCCESS ? 0 : -E_IO;
}

/* Bir uc noktadaki takilmayi (STALL) ya da yarim kalmis isi temizle: uc noktayi
 * sifirla/durdur ve halkanin okuma yerini bizim yazma yerimize tasi. */
static void ep_recover(struct usb_dev *d, int dci, struct ring *r, bool stalled) {
    uint32_t sd = (uint32_t)d->slot << 24 | (uint32_t)dci << 16;
    if (stalled) command(0, TRB_TYPE(T_RESET_EP) | sd, NULL);
    else command(0, TRB_TYPE(T_STOP_EP) | sd, NULL);
    command((r->phys + r->enq * sizeof(struct trb)) | r->cycle, TRB_TYPE(T_SET_DEQ) | sd, NULL);
}

/* Isi halkaya koy, zili cal, bitmesini bekle. Aktarilan bayt ya da -hata. */
static long run_td(struct usb_dev *d, int dci, struct ring *r, struct trb *items, int n, int timeout_ms) {
    xw.active = true; xw.done = false; xw.short_seen = false;
    xw.slot = d->slot; xw.dci = dci; xw.n = n;
    xw.cc = 0; xw.actual = 0;
    for (int i = 0; i < n; i++) xw.lens[i] = items[i].status & 0x1FFFF;
    ring_put(r, items, n, xw.addrs);
    db[d->slot] = (uint32_t)dci;
    bool ok = wait_for(&xw.done, timeout_ms);
    xw.active = false;
    if (!ok) { ep_recover(d, dci, r, false); return -E_TIMEDOUT; }
    if (xw.cc == CC_SUCCESS || xw.cc == CC_SHORT) return xw.actual;
    ep_recover(d, dci, r, true);
    return xw.cc == CC_STALL ? -E_PIPE : -E_IO;
}

/* Kontrol aktarimi (uc nokta 0). Veri aygitin tamponundan (d->buf) gecer. */
static long control(struct usb_dev *d, uint8_t type, uint8_t req, uint16_t value, uint16_t index, uint16_t len) {
    bool in = type & 0x80;
    struct trb t[3];
    int n = 0;
    uint64_t setup = type | (uint64_t)req << 8 | (uint64_t)value << 16 | (uint64_t)index << 32 | (uint64_t)len << 48;
    uint32_t trt = len ? (in ? 3u : 2u) : 0u;
    t[n++] = (struct trb){ setup, 8, TRB_TYPE(T_SETUP) | TRB_IDT | trt << 16 };
    if (len) t[n++] = (struct trb){ d->buf_phys, len, TRB_TYPE(T_DATA) | TRB_ISP | (in ? TRB_DIR_IN : 0) };
    t[n++] = (struct trb){ 0, 0, TRB_TYPE(T_STATUS) | TRB_IOC | ((len && in) ? 0 : TRB_DIR_IN) };
    long r = run_td(d, 1, &d->ep0, t, n, 2000);
    if (r < 0) return r;
    return len ? (long)xw.actual : 0;
}

static void handle_report(struct usb_dev *d, struct func *f, uint32_t len);
static void queue_report(struct usb_dev *d, struct func *f);

static void handle_event(const struct trb *e) {
    uint32_t type = TRB_GET(e->control);
    uint32_t cc = e->status >> 24;
    if (type == T_EV_CMD) {
        if (e->param == cmdw.ptr) { cmdw.cc = cc; cmdw.slot = e->control >> 24; cmdw.done = true; }
    } else if (type == T_EV_PORT) {
        uint32_t port = (uint32_t)(e->param >> 24) & 0xFF;
        if (port >= 1 && port <= max_ports) port_changed |= 1u << port;
    } else if (type == T_EV_TRANSFER) {
        int slot = (int)(e->control >> 24), dci = (int)(e->control >> 16) & 0x1F;
        uint32_t residue = e->status & 0xFFFFFF;
        if (xw.active && !xw.done && slot == xw.slot && dci == xw.dci) {
            int k = -1;
            for (int i = 0; i < xw.n; i++) if (xw.addrs[i] == e->param) k = i;
            if (k < 0) return;                    /* onceki bir isin gec gelen olayi */
            uint32_t before = 0;
            for (int i = 0; i < k; i++) before += xw.lens[i];
            if (cc == CC_SUCCESS || cc == CC_SHORT) {
                uint32_t got = xw.lens[k] > residue ? xw.lens[k] - residue : 0;
                if (dci == 1) {                     /* kontrol: kurulum, (veri), durum */
                    if (k == xw.n - 1) {
                        if (!xw.short_seen) xw.actual = xw.n > 2 ? xw.lens[1] : 0;
                        xw.cc = CC_SUCCESS; xw.done = true;
                    } else if (cc == CC_SHORT) {    /* veri kisa geldi; durum asamasi yine gelir */
                        xw.actual = got; xw.short_seen = true;
                    }
                } else if (cc == CC_SHORT || k == xw.n - 1) {
                    xw.actual = before + got; xw.cc = cc; xw.done = true;
                }
            } else { xw.cc = cc; xw.done = true; }
            return;
        }
        if (slot < 1 || slot > MAX_SLOTS || !devs[slot].present) return;
        struct usb_dev *d = &devs[slot];
        for (int i = 0; i < d->nfuncs; i++) {
            struct func *f = &d->funcs[i];
            if ((f->kind == F_KBD || f->kind == F_POINTER || f->kind == F_HUB) && dci == (f->ep_in & 0xF) * 2 + 1) {
                if (cc == CC_SUCCESS || cc == CC_SHORT) {
                    uint32_t want = f->mps_in < 64 ? f->mps_in : 64;
                    handle_report(d, f, want > residue ? want - residue : 0);
                    queue_report(d, f);
                }
                /* hata: aygit cikarilmis olabilir; port olayi gelince temizlenir */
            }
        }
    }
}

/* ================= Klavye surucusune gonderme ================= */
static int kbd_h = -1;

static void kbd_send(struct ipc_msg *m) {
    if (kbd_h < 0) kbd_h = name_lookup("klavye");
    if (kbd_h < 0) { kbd_h = -1; return; }
    int r = port_send_nb(kbd_h, m);
    if (r == -E_PIPE || r == -E_BADF) { handle_close(kbd_h); kbd_h = -1; }   /* klavye yeniden basladi */
}

/* HID tus numarasi (usage) -> PS/2 tarama kodu. 0x100: once 0xE0 gonderilir. */
static const uint16_t hid_to_ps2[0x68] = {
    [0x04] = 0x1E, 0x30, 0x2E, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26, 0x32, /* a-m */
    [0x11] = 0x31, 0x18, 0x19, 0x10, 0x13, 0x1F, 0x14, 0x16, 0x2F, 0x11, 0x2D, 0x15, 0x2C, /* n-z */
    [0x1E] = 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B,                 /* 1-0 */
    [0x28] = 0x1C, 0x01, 0x0E, 0x0F, 0x39, 0x0C, 0x0D, 0x1A, 0x1B, 0x2B, 0x2B, 0x27, 0x28, 0x29,
    [0x36] = 0x33, 0x34, 0x35, 0x3A,
    [0x3A] = 0x3B, 0x3C, 0x3D, 0x3E, 0x3F, 0x40, 0x41, 0x42, 0x43, 0x44, 0x57, 0x58,     /* F1-F12 */
    [0x47] = 0x46,
    [0x49] = 0x152, 0x147, 0x149, 0x153, 0x14F, 0x151, 0x14D, 0x14B, 0x150, 0x148,       /* Insert..Yukari */
    [0x53] = 0x45, 0x135, 0x37, 0x4A, 0x4E, 0x11C,
    [0x59] = 0x4F, 0x50, 0x51, 0x4B, 0x4C, 0x4D, 0x47, 0x48, 0x49, 0x52, 0x53,           /* tus takimi 1-9, 0, . */
    [0x64] = 0x56,
};
/* Degistirici bitleri: sol Ctrl, Shift, Alt, GUI, sag Ctrl, Shift, AltGr, GUI */
static const uint16_t mod_to_ps2[8] = { 0x1D, 0x2A, 0x38, 0, 0x11D, 0x36, 0x138, 0 };

static void send_code(uint16_t code, bool down) {
    if (!code) return;
    struct ipc_msg m;
    msg_init(&m, KBD_INJECT_SCANCODES);
    uint8_t b = (uint8_t)((code & 0x7F) | (down ? 0 : 0x80));
    if (code & 0x100) { m.arg[0] = 0xE0 | (int64_t)b << 8; m.arg[1] = 2; }
    else              { m.arg[0] = b; m.arg[1] = 1; }
    kbd_send(&m);
}

static bool has_key(const uint8_t *keys, uint8_t k) {
    for (int i = 0; i < 6; i++) if (keys[i] == k) return true;
    return false;
}

static void kbd_report(struct func *f, const uint8_t *r, uint32_t len) {
    if (len < 3 || r[2] == 1) return;            /* 1: cok fazla tus basili (gecersiz rapor) */
    uint8_t now[8] = { 0 };
    memcpy(now, r, len < 8 ? len : 8);
    uint8_t mods = now[0], old = f->last[0];
    for (int b = 0; b < 8; b++) if ((mods & ~old) & (1 << b)) send_code(mod_to_ps2[b], true);
    for (int i = 2; i < 8; i++) {                /* birakilan tuslar */
        uint8_t k = f->last[i];
        if (k >= 4 && k < 0x68 && !has_key(now + 2, k)) {
            send_code(hid_to_ps2[k], false);
            if (repeat_code == hid_to_ps2[k]) repeat_code = -1;
        }
    }
    for (int i = 2; i < 8; i++) {                /* yeni basilan tuslar */
        uint8_t k = now[i];
        if (k >= 4 && k < 0x68 && !has_key(f->last + 2, k) && hid_to_ps2[k]) {
            send_code(hid_to_ps2[k], true);
            uint16_t c = hid_to_ps2[k];
            if (c != 0x3A && c != 0x45 && c != 0x46) { repeat_code = c; repeat_next = uptime_ms() + 500; }
        }
    }
    for (int b = 0; b < 8; b++) if ((old & ~mods) & (1 << b)) send_code(mod_to_ps2[b], false);
    memcpy(f->last, now, 8);
    update_timer();
}

/* ================= Fare ve tablet ================= */
static int32_t get_field(const uint8_t *r, uint32_t len, const struct field *fl) {
    if (fl->off < 0 || fl->size == 0 || fl->size > 32) return 0;
    uint32_t v = 0;
    for (int i = 0; i < fl->size; i++) {
        uint32_t bit = (uint32_t)fl->off + (uint32_t)i;
        if (bit / 8 >= len) return 0;
        if (r[bit / 8] & (1u << (bit % 8))) v |= 1u << i;
    }
    if (fl->sign && fl->size < 32 && (v & (1u << (fl->size - 1)))) v |= ~0u << fl->size;
    return (int32_t)v;
}

static void pointer_report(struct func *f, const uint8_t *r, uint32_t len) {
    if (f->report_id) {                          /* rapor numarali aygit: once numara */
        if (len < 1 || r[0] != f->report_id) return;
        r++; len--;
    }
    int buttons = 0;
    static const int map[3] = { MOUSE_LEFT, MOUSE_RIGHT, MOUSE_MIDDLE };
    for (int i = 0; i < 3; i++) if (get_field(r, len, &f->btn[i])) buttons |= map[i];
    int32_t x = get_field(r, len, &f->x), y = get_field(r, len, &f->y);
    int32_t wheel = -get_field(r, len, &f->wheel);   /* HID: yukari +, bizde asagi + */
    struct ipc_msg m;
    if (f->abs) {
        if (f->x.max <= f->x.min || f->y.max <= f->y.min) return;
        int64_t ax = (int64_t)(x - f->x.min) * MOUSE_ABS_MAX / (f->x.max - f->x.min);
        int64_t ay = (int64_t)(y - f->y.min) * MOUSE_ABS_MAX / (f->y.max - f->y.min);
        if (ax < 0) ax = 0;
        if (ax > MOUSE_ABS_MAX) ax = MOUSE_ABS_MAX;
        if (ay < 0) ay = 0;
        if (ay > MOUSE_ABS_MAX) ay = MOUSE_ABS_MAX;
        msg_init(&m, KBD_INJECT_TABLET);
        m.arg[0] = ax; m.arg[1] = ay;
    } else {
        if (!x && !y && !wheel && buttons == f->last_buttons) return;
        msg_init(&m, KBD_INJECT_MOUSE);
        m.arg[0] = x; m.arg[1] = y;
    }
    m.arg[2] = buttons; m.arg[3] = wheel;
    f->last_buttons = buttons;
    kbd_send(&m);
}

/* HID rapor tanimini cozumle: X, Y, tekerlek ve ilk uc dugmenin raporun hangi
 * bitlerinde oldugunu bul. Tanim kisa "ogelerden" olusur: her ogenin ilk baytinda
 * boyu, turu (ana / genel / yerel) ve etiketi vardir. */
static bool parse_report(struct func *f, const uint8_t *p, uint32_t len) {
    uint32_t page = 0, rsize = 0, rcount = 0, rid = 0;
    int32_t lmin = 0, lmax = 0;
    uint32_t usages[16]; int nusage = 0;
    uint32_t umin = 0, umax = 0; bool have_range = false;
    uint32_t offset[256] = { 0 };                /* rapor numarasi basina bit konumu */
    bool found = false, any_id = false;
    struct field none = { -1, 0, false, 0, 0 };
    f->x = f->y = f->wheel = none;
    for (int i = 0; i < 3; i++) f->btn[i] = none;

    for (uint32_t i = 0; i < len; ) {
        uint8_t pre = p[i];
        if (pre == 0xFE) {                       /* uzun oge: atla */
            if (i + 1 >= len) break;
            i += 3 + p[i + 1];
            continue;
        }
        uint32_t sz = pre & 3; if (sz == 3) sz = 4;
        uint32_t type = (pre >> 2) & 3, tag = pre >> 4;
        if (i + 1 + sz > len) break;
        uint32_t u = 0;
        for (uint32_t k = 0; k < sz; k++) u |= (uint32_t)p[i + 1 + k] << (8 * k);
        int32_t s = (int32_t)u;
        if (sz == 1) s = (int8_t)u; else if (sz == 2) s = (int16_t)u;
        i += 1 + sz;

        if (type == 1) {                         /* genel */
            switch (tag) {
            case 0: page = u; break;
            case 1: lmin = s; break;
            case 2: lmax = (lmin >= 0 && sz < 4) ? (int32_t)u : s; break;
            case 7: rsize = u; break;
            case 8: rid = u & 0xFF; any_id = true; break;
            case 9: rcount = u; break;
            }
        } else if (type == 2) {                  /* yerel */
            uint32_t full = sz == 4 ? u : (page << 16 | u);
            if (tag == 0 && nusage < 16) usages[nusage++] = full;
            else if (tag == 1) { umin = full; have_range = true; }
            else if (tag == 2) { umax = full; have_range = true; }
        } else if (type == 0) {                  /* ana */
            if (tag == 8) {                      /* Input */
                bool constant = u & 1, variable = u & 2, relative = u & 4;
                for (uint32_t k = 0; k < rcount; k++) {
                    uint32_t usage = 0;
                    if (nusage) usage = usages[k < (uint32_t)nusage ? k : (uint32_t)nusage - 1];
                    else if (have_range) usage = umin + k <= umax ? umin + k : umax;
                    uint32_t bit = offset[rid] + k * rsize;
                    if (constant || !variable || bit > 0x7FFF) continue;
                    if (any_id && f->report_id && rid != f->report_id) continue;
                    struct field fl = { (int16_t)bit, (uint8_t)rsize, lmin < 0, lmin, lmax };
                    struct field *dst = NULL;
                    if (usage == 0x10030) dst = &f->x;
                    else if (usage == 0x10031) dst = &f->y;
                    else if (usage == 0x10038) dst = &f->wheel;
                    else if (usage >= 0x90001 && usage <= 0x90003) dst = &f->btn[usage - 0x90001];
                    if (!dst || dst->off >= 0) continue;
                    *dst = fl;
                    if (dst == &f->x) { f->abs = !relative; f->report_id = (uint8_t)rid; found = true; }
                }
                offset[rid] += rsize * rcount;
            } else if (tag == 9 || tag == 11) {  /* Output, Feature: giris raporunda yer tutmaz */
            }
            nusage = 0; have_range = false;
        }
    }
    return found && f->y.off >= 0;
}

/* ================= Aygit tanima ================= */
static uint32_t *in_ctx(struct usb_dev *d, int idx)  { return (uint32_t *)(d->in_ctx + idx * ctx_size); }
static uint32_t *out_ctx(struct usb_dev *d, int idx) { return (uint32_t *)(d->out_ctx + idx * ctx_size); }

static int dci_of(uint8_t ep) { return (ep & 0xF) * 2 + ((ep & 0x80) ? 1 : 0); }

static void queue_report(struct usb_dev *d, struct func *f) {
    uint32_t len = f->mps_in < 64 ? f->mps_in : 64;
    struct trb t = { f->buf_phys, len, TRB_TYPE(T_NORMAL) | TRB_IOC | TRB_ISP };
    ring_put(&f->ring_in, &t, 1, NULL);
    db[d->slot] = (uint32_t)dci_of(f->ep_in);
}

static void handle_report(struct usb_dev *d, struct func *f, uint32_t len) {
    if (f->kind == F_HUB) {                      /* hub: degisen portlarin bit haritasi */
        uint16_t bits = (uint16_t)((len > 0 ? f->buf[0] : 0) | (len > 1 ? f->buf[1] << 8 : 0));
        d->hub_change |= bits & 0xFFFE;
        return;
    }
    if (f->kind == F_KBD) kbd_report(f, f->buf, len);
    else pointer_report(f, f->buf, len);
}

/* Uc nokta baglamini doldur */
static void set_ep(struct usb_dev *d, uint8_t ep, int type, uint16_t mps, uint8_t interval, struct ring *r) {
    int dci = dci_of(ep);
    uint32_t *c = in_ctx(d, dci + 1);
    memset(c, 0, ctx_size);
    uint32_t iv = 0;
    if (type == 7) {                             /* kesme ucu: aralik 125 us cinsinden 2^iv */
        if (d->speed >= 3) iv = interval ? (uint32_t)interval - 1 : 0;
        else { uint32_t frames = interval ? interval : 1; iv = 3; while ((1u << (iv + 1)) <= frames * 8 && iv < 10) iv++; }
        if (iv > 15) iv = 15;
    }
    c[0] = iv << 16;
    c[1] = 3u << 1 | (uint32_t)type << 3 | (uint32_t)mps << 16;    /* 3 deneme, tur, paket boyu */
    c[2] = (uint32_t)r->phys | 1;
    c[3] = (uint32_t)(r->phys >> 32);
    c[4] = (type == 7 ? mps : 1024u) | (type == 7 ? (uint32_t)mps << 16 : 0);
    in_ctx(d, 0)[1] |= 1u << dci;
}

static long bot_command(struct usb_dev *d, struct func *f, const uint8_t *cdb, int cdb_len, bool in,
                        const uint64_t *phys, const uint32_t *lens, int nseg, uint32_t total);

static bool storage_setup(struct usb_dev *d, struct func *f) {
    int slot = -1;                               /* once cikarilmis bir diskin yerini (numarasini) kullan */
    for (int i = 0; i < disk_count && slot < 0; i++) if (disks[i].gone && disks[i].number >= 0) slot = i;
    if (slot < 0 && disk_count >= MAX_DISKS) return false;
    uint8_t *data = f->buf + 64;                 /* CBW 0, CSW 32, veri 64.. */
    uint64_t data_phys = f->buf_phys + 64;
    uint32_t dlen;
    uint8_t cdb[12];
    char model[48] = "";

    memset(cdb, 0, sizeof cdb); cdb[0] = 0x12; cdb[4] = 36;      /* INQUIRY */
    dlen = 36;
    if (bot_command(d, f, cdb, 6, true, &data_phys, &dlen, 1, 36) >= 0) {
        char v[9], p[17];
        memcpy(v, data + 8, 8); v[8] = 0;
        memcpy(p, data + 16, 16); p[16] = 0;
        for (int i = 7; i >= 0 && v[i] == ' '; i--) v[i] = 0;
        for (int i = 15; i >= 0 && p[i] == ' '; i--) p[i] = 0;
        snprintf(model, sizeof model, "%s %s", v, p);
    }
    for (int tries = 0; tries < 20; tries++) {   /* TEST UNIT READY: ortam hazir mi */
        memset(cdb, 0, sizeof cdb);
        if (bot_command(d, f, cdb, 6, false, NULL, NULL, 0, 0) >= 0) break;
        memset(cdb, 0, sizeof cdb); cdb[0] = 0x03; cdb[4] = 18;  /* REQUEST SENSE */
        dlen = 18;
        bot_command(d, f, cdb, 6, true, &data_phys, &dlen, 1, 18);
        sleep_ms(100);
    }
    memset(cdb, 0, sizeof cdb); cdb[0] = 0x25;                    /* READ CAPACITY (10) */
    dlen = 8;
    if (bot_command(d, f, cdb, 10, true, &data_phys, &dlen, 1, 8) < 0) {
        printf("usb: %s: kapasite okunamadı\n", d->name);
        return false;
    }
    uint32_t last = (uint32_t)data[0] << 24 | (uint32_t)data[1] << 16 | (uint32_t)data[2] << 8 | data[3];
    uint32_t bsize = (uint32_t)data[4] << 24 | (uint32_t)data[5] << 16 | (uint32_t)data[6] << 8 | data[7];
    /* Dosya sistemi 512 baytlik sektor kullanir. Buyuk bloklu (orn. 4 KiB) aygitlarda
     * her istek bloklara cevrilir; blogun bir kismina yazmak icin blok okunup degistirilir. */
    if (bsize < SECTOR || bsize > PAGE || bsize % SECTOR || (bsize & (bsize - 1))) {
        printf("usb: %s: %u baytlık sektör desteklenmiyor\n", d->name, bsize);
        return false;
    }
    if (slot < 0) { slot = disk_count++; disks[slot] = (struct disk){ .number = -1 }; }
    struct disk *k = &disks[slot];
    k->gone = false;
    k->gen++;
    k->dev = d;
    k->func = (int)(f - d->funcs);
    k->ratio = bsize / SECTOR;
    k->sectors = ((uint64_t)last + 1) * k->ratio;
    snprintf(k->model, sizeof k->model, "%s", model[0] ? model : d->name);
    f->disk = slot;
    return true;
}

static void register_disks(void);
static void attach_device(int parent, int root_port, int port, int speed);
static bool hub_setup(struct usb_dev *d, struct func *f);

static const char *speed_name(int s) {
    switch (s) { case 1: return "12 Mb/s"; case 2: return "1.5 Mb/s"; case 3: return "480 Mb/s";
                 case 4: return "5 Gb/s"; default: return "10+ Gb/s"; }
}

static void read_string(struct usb_dev *d, uint8_t idx, char *out, int size) {
    out[0] = 0;
    if (!idx) return;
    long r = control(d, 0x80, 6, 0x0300 | idx, 0x0409, 255);
    if (r < 4) return;
    int n = 0;
    uint32_t total = d->buf[0] < r ? d->buf[0] : (uint32_t)r;
    for (uint32_t i = 2; i + 1 < total && n < size - 1; i += 2) {
        uint16_t c = (uint16_t)(d->buf[i] | d->buf[i + 1] << 8);
        out[n++] = (c >= 32 && c < 127) ? (char)c : '?';
    }
    out[n] = 0;
}

static void attach_port(int port) {
    uint32_t ps = rd32(op, OP_PORTSC(port));
    if (!(ps & PS_PED)) {                        /* USB 2 portlari sifirlanarak acilir */
        uint32_t neutral = ps & ~(PS_PED | PS_PR | PS_CHANGE | PS_LWS | PS_WPR);
        wr32(op, OP_PORTSC(port), neutral | PS_PR);
        for (int i = 0; i < 50 && !(rd32(op, OP_PORTSC(port)) & PS_PRC); i++) sleep_ms(10);
        ps = rd32(op, OP_PORTSC(port));
        wr32(op, OP_PORTSC(port), (ps & ~(PS_PED | PS_PR | PS_CHANGE | PS_LWS | PS_WPR)) | (ps & PS_CHANGE));
        if (!(ps & PS_PED)) return;
        sleep_ms(10);
    }
    attach_device(0, port, port, (int)PS_SPEED(ps));
}

static void link_device(struct usb_dev *d, int slot) {      /* ust aygitin tablosuna yaz / sil */
    if (d->parent) devs[d->parent].child[d->port & 15] = (uint8_t)slot;
    else port_dev[d->root_port] = slot;
}

/* Yeni aygit: yuva ac, adres ver, tanimlari oku, suruculeri bagla.
 * parent: hub'in yuvasi (0 = kok port), port: ust aygittaki port numarasi. */
static void attach_device(int parent, int root_port, int port, int speed) {
    struct usb_dev *h = parent ? &devs[parent] : NULL;
    uint32_t route = 0;
    int tier = 1, tt_slot = 0, tt_port = 0;
    if (h) {
        tier = h->tier + 1;
        if (tier > 5) { printf("usb: hub zinciri çok derin\n"); return; }
        route = h->route | (uint32_t)(port > 15 ? 15 : port) << (4 * (h->tier - 1));
        if (speed <= 2 && h->speed == 3) { tt_slot = h->slot; tt_port = port; }
        else if (speed <= 2) { tt_slot = h->tt_slot; tt_port = h->tt_port; }
    }
    uint32_t slot = 0;
    if (command(0, TRB_TYPE(T_ENABLE_SLOT), &slot) < 0 || slot < 1 || slot > MAX_SLOTS) {
        printf("usb: port %d: aygıt yuvası açılamadı\n", port);
        return;
    }
    struct usb_dev *d = &devs[slot];
    if (!d->mem_ready) {
        d->out_ctx = dma_alloc(32 * ctx_size, &d->out_phys);
        d->in_ctx = dma_alloc(33 * ctx_size, &d->in_phys);
        d->buf = dma_alloc(PAGE, &d->buf_phys);
        if (!d->out_ctx || !d->in_ctx || !d->buf) return;
        for (int i = 0; i < MAX_FUNCS; i++) d->funcs[i].buf = dma_alloc(1024, &d->funcs[i].buf_phys);
        d->mem_ready = true;
    }
    d->slot = (int)slot; d->port = port; d->speed = speed;
    d->parent = parent; d->tier = tier; d->root_port = root_port; d->route = route;
    d->tt_slot = tt_slot; d->tt_port = tt_port;
    d->hub_ports = 0; d->hub_change = 0;
    memset(d->child, 0, sizeof d->child);
    d->nfuncs = 0; d->name[0] = 0;
    memset(d->out_ctx, 0, 32 * ctx_size);
    memset(d->in_ctx, 0, 33 * ctx_size);
    if (!ring_alloc(&d->ep0)) return;
    dcbaa[slot] = d->out_phys;

    /* Adres ver: yuva baglami + uc nokta 0 */
    uint16_t mps0 = speed >= 4 ? 512 : speed == 3 ? 64 : 8;
    in_ctx(d, 0)[1] = 3;                          /* A0 (yuva) + A1 (uc nokta 0) */
    in_ctx(d, 1)[0] = route | (uint32_t)speed << 20 | 1u << 27;
    in_ctx(d, 1)[1] = (uint32_t)root_port << 16;
    in_ctx(d, 1)[2] = (uint32_t)tt_slot | (uint32_t)tt_port << 8;
    uint32_t *e0 = in_ctx(d, 2);
    e0[1] = 3u << 1 | 4u << 3 | (uint32_t)mps0 << 16;
    e0[2] = (uint32_t)d->ep0.phys | 1;
    e0[3] = (uint32_t)(d->ep0.phys >> 32);
    e0[4] = 8;
    if (command(d->in_phys, TRB_TYPE(T_ADDRESS) | slot << 24, NULL) < 0) {
        printf("usb: port %d: adres verilemedi\n", port);
        goto fail;
    }
    d->present = true;
    link_device(d, (int)slot);

    /* Aygit tanimi: once ilk 8 bayt (uc nokta 0'in paket boyu icin) */
    if (control(d, 0x80, 6, 0x0100, 0, 8) < 8) { printf("usb: port %d: aygıt tanımı okunamadı\n", port); goto fail; }
    uint16_t real = speed >= 4 ? (uint16_t)(1u << d->buf[7]) : d->buf[7];
    if (real && real != mps0) {
        memset(d->in_ctx, 0, 3 * ctx_size);
        in_ctx(d, 0)[1] = 2;
        memcpy(in_ctx(d, 2), out_ctx(d, 1), ctx_size);
        in_ctx(d, 2)[1] = (in_ctx(d, 2)[1] & 0xFFFF) | (uint32_t)real << 16;
        command(d->in_phys, TRB_TYPE(T_EVAL) | slot << 24, NULL);
    }
    if (control(d, 0x80, 6, 0x0100, 0, 18) < 18) goto fail;
    uint8_t devdesc[18];
    memcpy(devdesc, d->buf, 18);
    d->vendor = (uint16_t)(devdesc[8] | devdesc[9] << 8);
    d->product = (uint16_t)(devdesc[10] | devdesc[11] << 8);
    char maker[32], prod[32];
    read_string(d, devdesc[14], maker, sizeof maker);
    read_string(d, devdesc[15], prod, sizeof prod);
    if (prod[0]) snprintf(d->name, sizeof d->name, "%s%s%s", maker, maker[0] ? " " : "", prod);
    else snprintf(d->name, sizeof d->name, "%04x:%04x", d->vendor, d->product);

    /* Yapilandirma tanimi: once 9 bayt (toplam boy), sonra hepsi */
    if (control(d, 0x80, 6, 0x0200, 0, 9) < 9) goto fail;
    uint16_t total = (uint16_t)(d->buf[2] | d->buf[3] << 8);
    uint8_t config_value = d->buf[5];
    if (total > PAGE) total = PAGE;
    long got = control(d, 0x80, 6, 0x0200, 0, total);
    if (got < 9) goto fail;
    uint8_t cfg[PAGE];
    memcpy(cfg, d->buf, (size_t)got);

    struct func *cur = NULL;
    for (long i = 0; i + 2 <= got && cfg[i] >= 2 && i + cfg[i] <= got; i += cfg[i]) {
        uint8_t *x = &cfg[i];
        if (x[1] == 4) {                         /* arayuz */
            cur = NULL;
            if (x[3] != 0 || d->nfuncs >= MAX_FUNCS) continue;     /* sadece varsayilan ayar */
            int kind = F_NONE;
            if (x[5] == 3) kind = (x[6] == 1 && x[7] == 1) ? F_KBD : F_POINTER;
            else if (x[5] == 8 && x[6] == 6 && x[7] == 0x50) kind = F_STORAGE;
            else if (x[5] == 9) kind = F_HUB;
            if (kind == F_NONE) continue;
            cur = &d->funcs[d->nfuncs++];
            uint8_t *keep = cur->buf; uint64_t keep_phys = cur->buf_phys;
            struct ring rin = cur->ring_in, rout = cur->ring_out;
            memset(cur, 0, sizeof *cur);
            cur->buf = keep; cur->buf_phys = keep_phys; cur->ring_in = rin; cur->ring_out = rout;
            cur->kind = kind; cur->iface = x[2]; cur->subclass = x[6]; cur->protocol = x[7];
            cur->disk = -1; cur->last_buttons = -1;
        } else if (x[1] == 0x21 && cur && x[0] >= 9) {           /* HID tanimi */
            cur->report_len = (uint16_t)(x[7] | x[8] << 8);
        } else if (x[1] == 5 && cur && x[0] >= 7) {              /* uc nokta */
            uint8_t addr = x[2], attr = x[3] & 3;
            uint16_t mps = (uint16_t)(((uint16_t)x[5] << 8 | x[4]) & 0x7FF);
            if ((cur->kind == F_KBD || cur->kind == F_POINTER || cur->kind == F_HUB) && attr == 3 && (addr & 0x80) && !cur->ep_in) {
                cur->ep_in = addr; cur->mps_in = mps; cur->interval = x[6];
            } else if (cur->kind == F_STORAGE && attr == 2) {
                if ((addr & 0x80) && !cur->ep_in) { cur->ep_in = addr; cur->mps_in = mps; }
                if (!(addr & 0x80) && !cur->ep_out) { cur->ep_out = addr; cur->mps_out = mps; }
            }
        }
    }
    /* Uc noktasi eksik arayuzleri at */
    int n = 0;
    for (int i = 0; i < d->nfuncs; i++) {
        struct func *f = &d->funcs[i];
        if (!f->ep_in || (f->kind == F_STORAGE && !f->ep_out)) continue;
        if (n != i) { struct func t = d->funcs[n]; d->funcs[n] = *f; *f = t; }
        n++;
    }
    d->nfuncs = n;
    if (n == 0) {
        printf("usb: %s (%04x:%04x, %s): desteklenmeyen aygıt\n", d->name, d->vendor, d->product, speed_name(speed));
        return;                                  /* yuva acik kalir; cikarilinca kapanir */
    }

    /* Uc noktalari ac (Configure Endpoint), sonra aygita yapilandirmayi sec */
    memset(d->in_ctx, 0, 33 * ctx_size);
    memcpy(in_ctx(d, 1), out_ctx(d, 0), ctx_size);
    int max_dci = 1;
    for (int i = 0; i < n; i++) {
        struct func *f = &d->funcs[i];
        if (!ring_alloc(&f->ring_in)) goto fail;
        if (f->kind == F_STORAGE) {
            if (!ring_alloc(&f->ring_out)) goto fail;
            set_ep(d, f->ep_in, 6, f->mps_in, 0, &f->ring_in);
            set_ep(d, f->ep_out, 2, f->mps_out, 0, &f->ring_out);
            if (dci_of(f->ep_out) > max_dci) max_dci = dci_of(f->ep_out);
        } else {
            set_ep(d, f->ep_in, 7, f->mps_in, f->interval, &f->ring_in);
        }
        if (dci_of(f->ep_in) > max_dci) max_dci = dci_of(f->ep_in);
    }
    in_ctx(d, 0)[1] |= 1;
    in_ctx(d, 1)[0] = (in_ctx(d, 1)[0] & ~(0x1Fu << 27)) | (uint32_t)max_dci << 27;
    in_ctx(d, 1)[3] = 0;
    if (command(d->in_phys, TRB_TYPE(T_CONFIG_EP) | slot << 24, NULL) < 0) {
        printf("usb: %s: uç noktalar açılamadı\n", d->name);
        goto fail;
    }
    if (control(d, 0x00, 9, config_value, 0, 0) < 0) { printf("usb: %s: yapılandırma seçilemedi\n", d->name); goto fail; }

    for (int i = 0; i < n; i++) {
        struct func *f = &d->funcs[i];
        if (f->kind == F_KBD) {
            control(d, 0x21, 0x0B, 0, (uint16_t)f->iface, 0);    /* SET_PROTOCOL: onyukleme */
            control(d, 0x21, 0x0A, 0, (uint16_t)f->iface, 0);    /* SET_IDLE: sadece degisince */
            printf("usb: klavye: %s (%s)\n", d->name, speed_name(speed));
            queue_report(d, f);
        } else if (f->kind == F_POINTER) {
            bool ok = false;
            uint16_t rl = f->report_len ? f->report_len : 256;
            if (rl > PAGE) rl = PAGE;
            long r = control(d, 0x81, 6, 0x2200, (uint16_t)f->iface, rl);
            if (r > 0) ok = parse_report(f, d->buf, (uint32_t)r);
            if (ok) {
                if (f->subclass == 1) control(d, 0x21, 0x0B, 1, (uint16_t)f->iface, 0);   /* rapor protokolu */
            } else if (f->subclass == 1 && f->protocol == 2) {   /* taninmadi: onyukleme faresi bicimi */
                control(d, 0x21, 0x0B, 0, (uint16_t)f->iface, 0);
                f->abs = false; f->report_id = 0;
                f->btn[0] = (struct field){ 0, 1, false, 0, 1 };
                f->btn[1] = (struct field){ 1, 1, false, 0, 1 };
                f->btn[2] = (struct field){ 2, 1, false, 0, 1 };
                f->x = (struct field){ 8, 8, true, -127, 127 };
                f->y = (struct field){ 16, 8, true, -127, 127 };
                f->wheel = (struct field){ 24, 8, true, -127, 127 };
                ok = true;
            }
            if (!ok) { f->kind = F_NONE; continue; }
            control(d, 0x21, 0x0A, 0, (uint16_t)f->iface, 0);
            printf("usb: %s: %s (%s)\n", f->abs ? "tablet" : "fare", d->name, speed_name(speed));
            queue_report(d, f);
        } else if (f->kind == F_HUB) {
            if (!hub_setup(d, f)) f->kind = F_NONE;
        } else if (f->kind == F_STORAGE) {
            if (storage_setup(d, f)) {
                struct disk *k = &disks[f->disk];
                printf("usb: bellek: %s, %lu MiB%s (%s)\n", k->model, (unsigned long)(k->sectors / 2048),
                       k->ratio > 1 ? (k->ratio == 8 ? ", 4 KiB blok" : ", büyük blok") : "", speed_name(speed));
                if (k->number >= 0) printf("usb: disk%d: %s (yeniden takıldı)\n", k->number, k->model);
            } else f->kind = F_NONE;
        }
    }
    register_disks();
    return;

fail:
    if (d->present) link_device(d, 0);
    d->present = false;
    command(0, TRB_TYPE(T_DISABLE_SLOT) | slot << 24, NULL);
    dcbaa[slot] = 0;
}

static void detach_device(int slot) {
    struct usb_dev *d = &devs[slot];
    if (!d->present) return;
    for (int s = 1; s <= MAX_SLOTS; s++)          /* hub ise once arkasindakiler */
        if (s != slot && devs[s].present && devs[s].parent == slot) detach_device(s);
    for (int i = 0; i < d->nfuncs; i++) {
        struct func *f = &d->funcs[i];
        if (f->kind == F_STORAGE && f->disk >= 0) disks[f->disk].gone = true;
        if (f->kind == F_KBD) {                  /* basili kalan tuslari birak */
            uint8_t empty[8] = { 0 };
            kbd_report(f, empty, 8);
        }
    }
    printf("usb: %s çıkarıldı\n", d->name[0] ? d->name : "aygıt");
    link_device(d, 0);
    d->present = false;
    d->nfuncs = 0;
    d->hub_ports = 0; d->hub_change = 0;
    command(0, TRB_TYPE(T_DISABLE_SLOT) | (uint32_t)slot << 24, NULL);
    dcbaa[slot] = 0;
}

/* ================= Hub (USB cogaltici) =================
 * Hub da bir USB aygitidir: portlarindaki degisiklikleri bir kesme ucundan bit haritasi
 * olarak bildirir. Port durumu, sifirlama ve guc "sinif istekleri" ile yonetilir. */
#define HUB_PORT_RESET  4
#define HUB_PORT_POWER  8

static long hub_status(struct usb_dev *h, int p, uint16_t *status, uint16_t *change) {
    long r = control(h, 0xA3, 0, 0, (uint16_t)p, 4);     /* GET_STATUS (port) */
    if (r < 4) return r < 0 ? r : -E_IO;
    *status = (uint16_t)(h->buf[0] | h->buf[1] << 8);
    *change = (uint16_t)(h->buf[2] | h->buf[3] << 8);
    return 0;
}

static void hub_clear_changes(struct usb_dev *h, int p, uint16_t change) {
    /* degisim bitleri -> CLEAR_FEATURE numaralari (USB 3 hub'larin fazladan uc biti var) */
    static const uint8_t feat[8] = { 16, 17, 18, 19, 20, 29, 25, 26 };
    for (int b = 0; b < 8; b++)
        if (change & (1u << b)) control(h, 0x23, 1, feat[b], (uint16_t)p, 0);
}

static bool hub_setup(struct usb_dev *d, struct func *f) {
    bool ss = d->speed >= 4;
    long r = control(d, 0xA0, 6, ss ? 0x2A00 : 0x2900, 0, 16);   /* hub tanimi */
    if (r < 7) { printf("usb: %s: hub tanımı okunamadı\n", d->name); return false; }
    int n = d->buf[2];
    uint16_t chars = (uint16_t)(d->buf[3] | d->buf[4] << 8);
    int pgood = d->buf[5] * 2;
    if (n > 15) n = 15;
    d->hub_ports = n;
    /* Yuva baglamina "bu bir hub, n portu var" yaz (Configure Endpoint, sadece yuva) */
    memset(d->in_ctx, 0, 33 * ctx_size);
    in_ctx(d, 0)[1] = 1;
    memcpy(in_ctx(d, 1), out_ctx(d, 0), ctx_size);
    in_ctx(d, 1)[0] |= 1u << 26;
    in_ctx(d, 1)[1] = (in_ctx(d, 1)[1] & 0x00FFFFFFu) | (uint32_t)n << 24;
    if (d->speed == 3) in_ctx(d, 1)[2] = (in_ctx(d, 1)[2] & ~(3u << 16)) | (uint32_t)((chars >> 5) & 3) << 16;
    in_ctx(d, 1)[3] = 0;
    if (command(d->in_phys, TRB_TYPE(T_CONFIG_EP) | (uint32_t)d->slot << 24, NULL) < 0)
        printf("usb: %s: hub bilgisi denetleyiciye verilemedi\n", d->name);
    if (ss) control(d, 0x20, 12, (uint16_t)(d->tier - 1), 0, 0);   /* SET_HUB_DEPTH */
    for (int p = 1; p <= n; p++) control(d, 0x23, 3, HUB_PORT_POWER, (uint16_t)p, 0);
    sleep_ms(pgood > 20 ? pgood : 20);
    sleep_ms(50);                                /* aygitlar baglanti kursun */
    printf("usb: hub: %s, %d port (%s)\n", d->name, n, speed_name(d->speed));
    for (int p = 1; p <= n; p++) d->hub_change |= (uint16_t)(1u << p);
    queue_report(d, f);
    return true;
}

static void hub_attach(struct usb_dev *h, int p) {
    uint16_t st, ch;
    sleep_ms(50);                                /* takilma sarsintisi gecsin */
    control(h, 0x23, 3, HUB_PORT_RESET, (uint16_t)p, 0);
    bool done = false;
    for (int i = 0; i < 50 && !done; i++) {
        sleep_ms(10);
        if (hub_status(h, p, &st, &ch) < 0) return;
        done = (ch & (1u << 4)) || !(st & (1u << 4));
    }
    if (hub_status(h, p, &st, &ch) < 0) return;
    hub_clear_changes(h, p, ch);
    if (!(st & 1) || !(st & 2)) return;          /* bagli ve acik degil */
    int speed = h->speed >= 4 ? 4 : (st & (1u << 9)) ? 2 : (st & (1u << 10)) ? 3 : 1;
    sleep_ms(10);
    attach_device(h->slot, h->root_port, p, speed);
}

static bool hub_check(struct usb_dev *h) {
    uint16_t pending = h->hub_change;
    h->hub_change = 0;
    bool any = false;
    for (int p = 1; p <= h->hub_ports && h->present; p++) {
        if (!(pending & (1u << p))) continue;
        any = true;
        uint16_t st, ch;
        if (hub_status(h, p, &st, &ch) < 0) continue;
        hub_clear_changes(h, p, ch);
        int child = h->child[p];
        if (!(st & 1) && child) detach_device(child);
        else if ((st & 1) && !child) hub_attach(h, p);
    }
    return any;
}

static void check_ports(void) {
    bool work = true;
    while (work) {
        work = false;
        while (port_changed) {
            int port = __builtin_ctz(port_changed);
            port_changed &= ~(1u << port);
            uint32_t ps = rd32(op, OP_PORTSC(port));
            wr32(op, OP_PORTSC(port), (ps & ~(PS_PED | PS_PR | PS_CHANGE | PS_LWS | PS_WPR)) | (ps & PS_CHANGE));
            if ((ps & PS_CCS) && !port_dev[port]) attach_port(port);
            else if (!(ps & PS_CCS) && port_dev[port]) detach_device(port_dev[port]);
            work = true;
        }
        for (int s = 1; s <= MAX_SLOTS; s++)
            if (devs[s].present && devs[s].hub_ports && devs[s].hub_change && hub_check(&devs[s])) work = true;
        if (work) process_events();
    }
}

/* ================= Yigin depolama (Bulk-Only Transport) =================
 * Her komut uc adimdir: 31 baytlik komut paketi (CBW, icinde SCSI komutu) disari,
 * varsa veri (iceri ya da disari), sonra 13 baytlik durum paketi (CSW) iceri. */
static long bulk(struct usb_dev *d, struct func *f, bool in, const uint64_t *phys, const uint32_t *lens, int n) {
    struct trb t[24];
    if (n > 24) return -E_INVAL;
    for (int i = 0; i < n; i++)
        t[i] = (struct trb){ phys[i], lens[i], TRB_TYPE(T_NORMAL) | TRB_ISP | (i + 1 < n ? TRB_CH : TRB_IOC) };
    uint8_t ep = in ? f->ep_in : f->ep_out;
    return run_td(d, dci_of(ep), in ? &f->ring_in : &f->ring_out, t, n, 10000);
}

static void clear_halt(struct usb_dev *d, uint8_t ep) {
    control(d, 0x02, 1, 0, ep, 0);               /* CLEAR_FEATURE(ENDPOINT_HALT) */
}

static void bot_reset(struct usb_dev *d, struct func *f) {
    control(d, 0x21, 0xFF, 0, (uint16_t)f->iface, 0);   /* Bulk-Only Mass Storage Reset */
    clear_halt(d, f->ep_in);
    clear_halt(d, f->ep_out);
}

static long bot_command(struct usb_dev *d, struct func *f, const uint8_t *cdb, int cdb_len, bool in,
                        const uint64_t *phys, const uint32_t *lens, int nseg, uint32_t total) {
    uint8_t *cbw = f->buf, *csw = f->buf + 32;
    uint32_t tag = ++f->tag;
    memset(cbw, 0, 31);
    cbw[0] = 'U'; cbw[1] = 'S'; cbw[2] = 'B'; cbw[3] = 'C';
    memcpy(cbw + 4, &tag, 4);
    memcpy(cbw + 8, &total, 4);
    cbw[12] = in ? 0x80 : 0;
    cbw[14] = (uint8_t)cdb_len;
    memcpy(cbw + 15, cdb, (size_t)cdb_len);
    uint64_t p = f->buf_phys; uint32_t l = 31;
    long r = bulk(d, f, false, &p, &l, 1);
    if (r < 0) { bot_reset(d, f); return -E_IO; }
    if (total) {
        r = bulk(d, f, in, phys, lens, nseg);
        if (r == -E_PIPE) clear_halt(d, in ? f->ep_in : f->ep_out);   /* durum paketini yine oku */
        else if (r < 0) { bot_reset(d, f); return r; }
    }
    p = f->buf_phys + 32; l = 13;
    memset(csw, 0, 13);
    r = bulk(d, f, true, &p, &l, 1);
    if (r == -E_PIPE) { clear_halt(d, f->ep_in); r = bulk(d, f, true, &p, &l, 1); }
    if (r < 13 || memcmp(csw, "USBS", 4) != 0 || memcmp(csw + 4, &tag, 4) != 0) { bot_reset(d, f); return -E_IO; }
    if (csw[12] == 2) { bot_reset(d, f); return -E_IO; }   /* faz hatasi */
    return csw[12] == 0 ? 0 : -E_IO;
}

/* ================= Disk istemcileri (nvme ile ayni duzen) ================= */
static struct client *find_client(uint64_t pid) {
    for (int i = 0; i < MAX_CLIENTS; i++) if (clients[i].pid == pid) return &clients[i];
    return NULL;
}

static long attach(uint64_t pid, int h) {
    if (h < 0) return -E_BADF;
    long size = mem_size(h);
    if (size <= 0 || size > (long)sizeof(clients[0].phys) / 8 * PAGE) { handle_close(h); return -E_INVAL; }
    struct client *c = find_client(pid);
    if (!c) {
        static int victim;
        for (int i = 0; i < MAX_CLIENTS && !c; i++) if (!clients[i].pid) c = &clients[i];
        if (!c) c = &clients[victim++ % MAX_CLIENTS];
    }
    if (c->pid) { if (c->va) mem_unmap(c->va); handle_close(c->handle); }
    c->pid = 0;
    c->va = NULL;
    for (long off = 0; off < size; off += PAGE) {
        long ph = mem_phys(h, (size_t)off);
        if (ph < 0) { handle_close(h); return ph; }
        c->phys[off / PAGE] = (uint64_t)ph;
    }
    void *va = mem_map(h);
    c->va = (long)va < 0 ? NULL : va;
    c->pid = pid; c->handle = h; c->size = (uint64_t)size;
    return 0;
}

/* Aygit bloklarini oku / yaz: dlba ve dcount aygitin kendi blok biriminde */
static long dev_io(struct disk *k, uint64_t dlba, uint64_t dcount, uint64_t *phys, uint32_t *lens, int n,
                   uint32_t len, bool write) {
    if (dlba + dcount > 0xFFFFFFFFull) return -E_INVAL;
    struct usb_dev *d = k->dev;
    struct func *f = &d->funcs[k->func];
    uint8_t cdb[10] = { write ? 0x2A : 0x28, 0,
                        (uint8_t)(dlba >> 24), (uint8_t)(dlba >> 16), (uint8_t)(dlba >> 8), (uint8_t)dlba,
                        0, (uint8_t)(dcount >> 8), (uint8_t)dcount, 0 };
    long r = bot_command(d, f, cdb, 10, !write, phys, lens, n, len);
    if (r < 0 && !k->gone) r = bot_command(d, f, cdb, 10, !write, phys, lens, n, len);   /* bir kez daha */
    return r < 0 ? -E_IO : 0;
}

/* Istemci tamponunun [off, off+len) kismini fiziksel parcalara bol */
static int segments(struct client *c, uint64_t off, uint64_t len, uint64_t *phys, uint32_t *lens) {
    int n = 0;
    for (uint64_t pos = off; pos < off + len; ) {
        uint64_t in_page = PAGE - pos % PAGE;
        uint64_t take = off + len - pos < in_page ? off + len - pos : in_page;
        phys[n] = c->phys[pos / PAGE] + pos % PAGE; lens[n] = (uint32_t)take; n++;
        pos += take;
    }
    return n;
}

static uint8_t *bounce;                          /* bir aygit blogu (en fazla 4 KiB) */
static uint64_t bounce_phys;

static long transfer(struct disk *k, struct client *c, uint64_t lba, uint64_t count, uint64_t off, bool write) {
    if (!c) return -E_BADF;
    if (k->gone) return -E_IO;
    if (count == 0 || count > BLK_MAX_SECTORS) return -E_INVAL;
    if (lba + count > k->sectors || lba + count < lba) return -E_INVAL;
    if (off + count * SECTOR > c->size) return -E_INVAL;
    uint64_t phys[24]; uint32_t lens[24];
    uint32_t m = k->ratio;
    uint64_t end = lba + count;
    while (lba < end) {
        if (lba % m == 0 && end - lba >= m) {    /* butun bloklar: dogrudan istemcinin tamponuna */
            uint64_t blocks = (end - lba) / m;
            uint64_t len = blocks * m * SECTOR;
            int n = segments(c, off, len, phys, lens);
            long r = dev_io(k, lba / m, blocks, phys, lens, n, (uint32_t)len, write);
            if (r < 0) return r;
            lba += blocks * m; off += len;
            continue;
        }
        /* blogun bir kismi: blogu ara tampona oku, gerekeni kopyala (yazarken degistirip geri yaz) */
        if (!c->va) return -E_IO;
        if (!bounce && !(bounce = dma_alloc(PAGE, &bounce_phys))) return -E_NOMEM;
        uint64_t first = lba % m, take = m - first < end - lba ? m - first : end - lba;
        uint32_t blen = m * SECTOR;
        long r = dev_io(k, lba / m, 1, &bounce_phys, &blen, 1, blen, false);
        if (r < 0) return r;
        if (write) {
            memcpy(bounce + first * SECTOR, c->va + off, take * SECTOR);
            r = dev_io(k, lba / m, 1, &bounce_phys, &blen, 1, blen, true);
            if (r < 0) return r;
        } else memcpy(c->va + off, bounce + first * SECTOR, take * SECTOR);
        lba += take; off += take * SECTOR;
    }
    return 0;
}

static long flush(struct disk *k) {
    if (k->gone) return -E_IO;
    uint8_t cdb[10] = { 0x35 };                  /* SYNCHRONIZE CACHE: desteklemeyen aygit da olur */
    bot_command(k->dev, &k->dev->funcs[k->func], cdb, 10, false, NULL, NULL, 0, 0);
    return 0;
}

/* ================= Disk numarasi alma ================= */
static void register_disks(void) {
    if (wait_count && !storage_announced) {      /* onceki suruculer hazir mi */
        bool all = true;
        for (int i = 0; i < wait_count; i++) {
            if (!wait_names[i]) continue;
            int h = name_lookup(wait_names[i]);
            if (h >= 0) { handle_close(h); wait_names[i] = NULL; }
            else all = false;
        }
        if (!all && uptime_ms() < wait_until_ms) return;
    }
    for (int i = 0; i < disk_count; i++) {
        struct disk *k = &disks[i];
        if (k->number >= 0 || k->gone) continue;
        k->number = disk_register(main_port);
        if (k->number < 0) { printf("usb: disk adı alınamadı\n"); k->gone = true; continue; }
        printf("usb: disk%d: %s\n", k->number, k->model);
    }
    if (!storage_announced) { storage_ready("usb", main_port); storage_announced = true; }
    update_timer();
}

/* ================= Zamanlayici: tus tekrari ================= */
static void tick(void) {
    if (repeat_code >= 0) {
        long now = uptime_ms();
        if (now >= repeat_next) {
            send_code((uint16_t)repeat_code, true);
            repeat_next = now + 33;              /* saniyede ~30 */
        }
    }
}

/* ================= Baslatma ================= */
static bool init_controller(void) {
    struct pci_info info;
    if (pci_info(&info) < 0) { printf("usb: aygıt bilgisi alınamadı\n"); return false; }
    if (!info.bar_size[0] || info.bar_io[0]) { printf("usb: BAR0 yok\n"); return false; }
    size_t bar_size = info.bar_size[0] < 0x100000 ? info.bar_size[0] : 0x100000;
    cap = mmio_map(info.bar[0], bar_size);
    if ((long)cap < 0) { printf("usb: yazmaçlar eşlenemedi\n"); return false; }
    pci_write(0x04, 2, (uint32_t)pci_read(0x04, 2) | (1u << 1) | (1u << 2));   /* bellek + DMA */

    op = cap + (rd32(cap, CAP_CAPLENGTH) & 0xFF);
    rt = cap + (rd32(cap, CAP_RTSOFF) & ~0x1Fu);
    db = (volatile uint32_t *)(cap + (rd32(cap, CAP_DBOFF) & ~0x3u));
    uint32_t hcs1 = rd32(cap, CAP_HCSPARAMS1), hcs2 = rd32(cap, CAP_HCSPARAMS2), hcc1 = rd32(cap, CAP_HCCPARAMS1);
    max_slots = hcs1 & 0xFF;
    max_ports = hcs1 >> 24;
    if (max_slots > MAX_SLOTS) max_slots = MAX_SLOTS;
    if (max_ports > MAX_PORTS - 1) max_ports = MAX_PORTS - 1;
    if (hcc1 & (1u << 2)) ctx_size = 64;

    /* BIOS'tan devral (USB Legacy Support yetenegi) */
    uint32_t xecp = (hcc1 >> 16) << 2;
    for (int guard = 0; xecp && xecp < bar_size && guard < 64; guard++) {
        uint32_t v = rd32(cap, xecp);
        if ((v & 0xFF) == 1) {
            wr32(cap, xecp, v | (1u << 24));                     /* isletim sistemi sahibi */
            for (int i = 0; i < 100 && (rd32(cap, xecp) & (1u << 16)); i++) sleep_ms(10);
            wr32(cap, xecp + 4, rd32(cap, xecp + 4) & 0xFFFF1FEEu);   /* BIOS SMI'larini kapat */
        }
        uint32_t next = (v >> 8) & 0xFF;
        if (!next) break;
        xecp += next << 2;
    }

    /* Durdur ve sifirla */
    for (int i = 0; i < 100 && (rd32(op, OP_USBSTS) & STS_CNR); i++) sleep_ms(10);
    wr32(op, OP_USBCMD, rd32(op, OP_USBCMD) & ~CMD_RS);
    for (int i = 0; i < 100 && !(rd32(op, OP_USBSTS) & STS_HCH); i++) sleep_ms(1);
    wr32(op, OP_USBCMD, CMD_HCRST);
    for (int i = 0; i < 100 && (rd32(op, OP_USBCMD) & CMD_HCRST); i++) sleep_ms(10);
    for (int i = 0; i < 100 && (rd32(op, OP_USBSTS) & STS_CNR); i++) sleep_ms(10);
    if (rd32(op, OP_USBCMD) & CMD_HCRST) { printf("usb: denetleyici sıfırlanamadı\n"); return false; }
    sleep_ms(10);

    wr32(op, OP_CONFIG, max_slots);
    uint64_t phys;
    dcbaa = dma_alloc((max_slots + 1) * 8, &phys);
    if (!dcbaa) return false;
    uint32_t scratch = ((hcs2 >> 21) & 0x1F) << 5 | (hcs2 >> 27);
    if (scratch) {                               /* denetleyicinin kendi kullanacagi sayfalar */
        uint64_t arr_phys;
        uint64_t *arr = dma_alloc(scratch * 8, &arr_phys);
        if (!arr) return false;
        for (uint32_t i = 0; i < scratch; i++) if (!dma_alloc(PAGE, &arr[i])) return false;
        dcbaa[0] = arr_phys;
    }
    wr64(op, OP_DCBAAP, phys);

    if (!ring_alloc(&cmd_ring)) return false;
    wr64(op, OP_CRCR, cmd_ring.phys | 1);

    ev = dma_alloc(EV_TRBS * sizeof(struct trb), &ev_phys);
    uint64_t erst_phys;
    uint64_t *erst = dma_alloc(16, &erst_phys);
    if (!ev || !erst) return false;
    erst[0] = ev_phys;
    erst[1] = EV_TRBS;
    wr32(rt, IR_ERSTSZ, 1);
    wr64(rt, IR_ERDP, ev_phys);
    wr64(rt, IR_ERSTBA, erst_phys);
    wr32(rt, IR_IMOD, 160);                      /* kesmeler arasi en az 40 us */
    wr32(rt, IR_IMAN, IMAN_IP | IMAN_IE);

    if (irq_bind_msi(main_port) >= 0) have_irq = true;
    else printf("usb: kesme yok, yoklama ile çalışılacak\n");

    wr32(op, OP_USBCMD, CMD_RS | CMD_INTE);
    for (int i = 0; i < 100 && (rd32(op, OP_USBSTS) & STS_HCH); i++) sleep_ms(1);
    if (rd32(op, OP_USBSTS) & STS_HCH) { printf("usb: denetleyici çalışmadı\n"); return false; }
    uint32_t ver = rd32(cap, CAP_CAPLENGTH) >> 16;
    printf("usb: xHCI %x.%02x, %u port\n", ver >> 8, ver & 0xFF, max_ports);
    return true;
}

static void serve(struct ipc_msg *m) {
    struct ipc_msg resp;
    msg_init(&resp, m->type);
    long r;
    int di = (int)m->arg[BLK_ARG_DISK];
    struct disk *k = NULL;
    for (int i = 0; i < disk_count; i++) if (disks[i].number >= 0 && disks[i].number == di) k = &disks[i];
    switch (m->type) {
    case BLK_ATTACH: r = attach(m->sender, m->cap); m->cap = IPC_NO_HANDLE; break;
    case BLK_INFO:
        if (!k) { r = -E_NOENT; break; }
        r = k->gone ? -E_IO : (long)k->sectors;
        resp.arg[1] = SECTOR;
        resp.arg[2] = k->gen;
        resp.arg[3] = (int64_t)k->ratio * SECTOR;
        msg_set_text(&resp, k->model);
        break;
    case BLK_READ:
    case BLK_WRITE:
        if (!k) { r = -E_NOENT; break; }
        r = transfer(k, find_client(m->sender), (uint64_t)m->arg[0], (uint64_t)m->arg[1], (uint64_t)m->arg[2],
                     m->type == BLK_WRITE);
        break;
    case BLK_FLUSH: r = k ? flush(k) : -E_NOENT; break;
    default:        r = -E_NOSYS; break;
    }
    if (m->cap >= 0) handle_close(m->cap);
    resp.arg[0] = r;
    if (m->reply >= 0) ipc_reply(m, &resp);
}

int main(int argc, char **argv) {
    main_port = port_create();
    if (main_port < 0) return 1;
    wait_names = argv + 1;
    wait_count = argc > 1 ? argc - 1 : 0;
    wait_until_ms = uptime_ms() + 15000;
    if (!init_controller()) return 1;

    sleep_ms(50);                                /* USB 3 baglantilari kurulsun */
    for (uint32_t p = 1; p <= max_ports; p++) port_changed |= 1u << p;
    check_ports();
    register_disks();

    for (;;) {
        process_events();
        check_ports();
        if (!storage_announced) register_disks();
        update_timer();
        struct ipc_msg m;
        if (stash_n) {
            m = stash[0];
            for (int i = 1; i < stash_n; i++) stash[i - 1] = stash[i];
            stash_n--;
        } else if (port_recv(main_port, &m) < 0) continue;
        if (m.type == IPC_TYPE_IRQ) continue;
        if (m.type == IPC_TYPE_TIMER) { tick(); continue; }
        serve(&m);
    }
}

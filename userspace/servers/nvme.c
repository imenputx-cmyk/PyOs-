/* nvme - NVMe disk surucusu. Kullanici alaninda calisir.
 *
 * NVMe, SSD'lerin PCIe uzerinden dogrudan konustugu modern arayuzdur. AHCI'den
 * cok daha sadedir:
 *  - Komutlar 64 baytlik kayitlardir. "Gonderim kuyruguna" (SQ) yazilir, sonra
 *    denetleyicinin "zil" (doorbell) yazmacina yeni sira numarasi yazilir.
 *  - Denetleyici isi bitirince "tamamlanma kuyruguna" (CQ) 16 baytlik bir kayit
 *    yazar ve kesme (MSI-X) gonderir. Kaydin "faz" biti her turda tersine doner;
 *    boylece yeni kayit eskisinden ayirt edilir.
 *  - Bir "yonetim" kuyrugu (aygiti tanimak, kuyruk acmak) ve en az bir "G/C"
 *    kuyrugu (okuma/yazma) vardir.
 *  - Veri adresleri PRP ile verilir: her sayfanin fiziksel adresi. Iki sayfadan
 *    fazlaysa adresler bir sayfalik listeye yazilir.
 *
 * Diskteki her "ad alani" (namespace) ayri bir disk gibidir: ilk bos "diskN"
 * adiyla kaydolur (pyos/block.h). */
#include <pyos.h>
#include <pyos/block.h>

/* ---- Denetleyici yazmaclari ---- */
#define REG_CAP    0x00          /* yetenekler (64 bit) */
#define REG_VS     0x08          /* surum */
#define REG_INTMS  0x0C
#define REG_CC     0x14          /* ayarlar */
#define REG_CSTS   0x1C          /* durum */
#define REG_AQA    0x24          /* yonetim kuyrugu boyutlari */
#define REG_ASQ    0x28          /* yonetim SQ adresi (64 bit) */
#define REG_ACQ    0x30          /* yonetim CQ adresi (64 bit) */
#define CC_EN      (1u << 0)
#define CSTS_RDY   (1u << 0)
#define CSTS_CFS   (1u << 1)     /* olumcul hata */

/* ---- Komutlar ---- */
#define ADM_CREATE_SQ  0x01
#define ADM_CREATE_CQ  0x05
#define ADM_IDENTIFY   0x06
#define IO_FLUSH       0x00
#define IO_WRITE       0x01
#define IO_READ        0x02

#define QSIZE        64          /* kuyruk basina girdi */
#define MAX_DISKS    4
#define MAX_CLIENTS  8
#define SECTOR       512
#define PAGE         4096

struct sqe {                     /* gonderim kaydi (64 bayt) */
    uint32_t cdw0;               /* islem kodu | komut numarasi << 16 */
    uint32_t nsid;
    uint64_t reserved;
    uint64_t mptr;
    uint64_t prp1, prp2;
    uint32_t cdw10, cdw11, cdw12, cdw13, cdw14, cdw15;
};

struct cqe {                     /* tamamlanma kaydi (16 bayt) */
    uint32_t result;
    uint32_t reserved;
    uint16_t sq_head, sq_id;
    uint16_t cid;
    uint16_t status;             /* bit 0: faz, bit 1-15: durum (0 = basarili) */
};

struct queue {
    volatile struct sqe *sq;
    volatile struct cqe *cq;
    uint64_t sq_phys, cq_phys;
    uint16_t tail, head, phase, id;
};

/* DMA bellegi yerlesimi (fiziksel olarak art arda) */
#define OFF_ASQ   0x0000
#define OFF_ACQ   0x1000
#define OFF_IOSQ  0x2000
#define OFF_IOCQ  0x3000
#define OFF_IDENT 0x4000         /* IDENTIFY sonucu */
#define OFF_PRP   0x5000         /* PRP listesi */
#define DMA_SIZE  0x6000

struct disk {
    uint32_t nsid;
    uint64_t sectors;
    int      number;             /* diskN */
};

struct client {
    uint64_t  pid;
    int       handle;
    uint8_t  *va;
    uint64_t  size;
    uint64_t  phys[256];
};

static volatile uint8_t *regs;
static uint8_t          *dma;
static uint64_t          dma_phys;
static uint32_t          db_stride;
static struct queue      admin, io;
static uint16_t          next_cid;
static int               irq_port = -1;
static struct disk       disks[MAX_DISKS];
static int               disk_count;
static struct client     clients[MAX_CLIENTS];
static char              model[41];
static uint32_t          max_pages = 32;  /* bir istekte en fazla sayfa (MDTS) */

static inline uint32_t rd32(uint32_t off)              { return *(volatile uint32_t *)(regs + off); }
static inline void     wr32(uint32_t off, uint32_t v)  { *(volatile uint32_t *)(regs + off) = v; }
static inline uint64_t rd64(uint32_t off)              { return rd32(off) | (uint64_t)rd32(off + 4) << 32; }
static inline void     wr64(uint32_t off, uint64_t v)  { wr32(off, (uint32_t)v); wr32(off + 4, (uint32_t)(v >> 32)); }

static void sq_doorbell(struct queue *q) { wr32(0x1000 + (2 * q->id) * db_stride, q->tail); }
static void cq_doorbell(struct queue *q) { wr32(0x1000 + (2 * q->id + 1) * db_stride, q->head); }

/* Komutu kuyruga koy, bitmesini bekle. 0, -E_IO ya da -E_TIMEDOUT. */
static int submit(struct queue *q, struct sqe *cmd, uint32_t *result) {
    uint16_t cid = next_cid++;
    cmd->cdw0 = (cmd->cdw0 & 0xFFFF) | (uint32_t)cid << 16;
    volatile struct sqe *slot = &q->sq[q->tail];
    const uint32_t *src = (const uint32_t *)cmd;
    volatile uint32_t *dst = (volatile uint32_t *)slot;
    for (int i = 0; i < 16; i++) dst[i] = src[i];
    q->tail = (uint16_t)((q->tail + 1) % QSIZE);
    __sync_synchronize();
    sq_doorbell(q);

    long start = uptime_ms();
    bool armed = false;
    for (long spins = 0; ; spins++) {
        volatile struct cqe *e = &q->cq[q->head];
        if ((e->status & 1) == q->phase) {
            __sync_synchronize();
            uint16_t status = e->status >> 1;
            uint16_t got = e->cid;
            if (result) *result = e->result;
            q->head = (uint16_t)((q->head + 1) % QSIZE);
            if (q->head == 0) q->phase ^= 1;
            cq_doorbell(q);
            if (got != cid) continue;                  /* eski bir kayit (olmamali) */
            if (armed) timer_set(irq_port, 0, 0);
            return status ? -E_IO : 0;
        }
        if (rd32(REG_CSTS) & CSTS_CFS || uptime_ms() - start > 5000) {
            if (armed) timer_set(irq_port, 0, 0);
            return rd32(REG_CSTS) & CSTS_CFS ? -E_IO : -E_TIMEDOUT;
        }
        if (irq_port >= 0 && spins > 4) {
            /* Kesme gelene kadar uyu. Ama bir kesme kaybolursa (nadiren ilk MSI-X
             * kesmesi gelmiyor) sonsuza kadar uyumamak icin 50 ms'de bir kuyruga bak. */
            if (!armed) { timer_set(irq_port, 50, 50); armed = true; }
            struct ipc_msg m;
            port_recv(irq_port, &m);
        } else if (spins > 100) {
            yield();
        }
    }
}

static int identify(uint32_t cns, uint32_t nsid) {
    struct sqe c = { 0 };
    c.cdw0 = ADM_IDENTIFY;
    c.nsid = nsid;
    c.prp1 = dma_phys + OFF_IDENT;
    c.cdw10 = cns;
    memset(dma + OFF_IDENT, 0, PAGE);
    return submit(&admin, &c, NULL);
}

static void setup_queue(struct queue *q, uint16_t id, uint32_t sq_off, uint32_t cq_off) {
    q->sq = (volatile struct sqe *)(dma + sq_off);
    q->cq = (volatile struct cqe *)(dma + cq_off);
    q->sq_phys = dma_phys + sq_off;
    q->cq_phys = dma_phys + cq_off;
    q->tail = q->head = 0;
    q->phase = 1;
    q->id = id;
    memset(dma + sq_off, 0, PAGE);
    memset(dma + cq_off, 0, PAGE);
}

static void trim(char *s, int n) {
    s[n] = '\0';
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\0')) s[--n] = '\0';
}

static bool init_controller(void) {
    struct pci_info info;
    if (pci_info(&info) < 0) { printf("nvme: aygıt bilgisi alınamadı\n"); return false; }
    if (!info.bar_size[0] || info.bar_io[0]) { printf("nvme: BAR0 yok\n"); return false; }
    regs = mmio_map(info.bar[0], info.bar_size[0] < 0x4000 ? info.bar_size[0] : 0x4000);
    if ((long)regs < 0) { printf("nvme: yazmaçlar eşlenemedi\n"); return false; }
    pci_write(0x04, 2, (uint32_t)pci_read(0x04, 2) | (1u << 1) | (1u << 2));   /* bellek + DMA */

    uint64_t cap = rd64(REG_CAP);
    db_stride = 4u << ((cap >> 32) & 0xF);
    uint32_t timeout_ms = (uint32_t)((cap >> 24) & 0xFF) * 500 + 500;
    uint32_t mqes = (uint32_t)(cap & 0xFFFF) + 1;
    if (mqes < QSIZE) { printf("nvme: kuyruk çok küçük (%u)\n", mqes); return false; }
    if (((cap >> 48) & 0xF) > 0) { printf("nvme: 4 KiB sayfa desteklenmiyor\n"); return false; }

    int h = mem_create(DMA_SIZE, MEM_CONTIGUOUS);
    if (h < 0) return false;
    dma = mem_map(h);
    dma_phys = (uint64_t)mem_phys(h, 0);
    if ((long)dma < 0 || (long)dma_phys < 0) return false;

    /* Denetleyiciyi kapat (aygit yazilimi kullanmis olabilir), kapanmasini bekle */
    wr32(REG_CC, rd32(REG_CC) & ~CC_EN);
    for (uint32_t t = 0; (rd32(REG_CSTS) & CSTS_RDY) && t < timeout_ms; t++) sleep_ms(1);
    if (rd32(REG_CSTS) & CSTS_RDY) { printf("nvme: denetleyici kapanmadı\n"); return false; }

    setup_queue(&admin, 0, OFF_ASQ, OFF_ACQ);
    wr32(REG_AQA, (QSIZE - 1) << 16 | (QSIZE - 1));
    wr64(REG_ASQ, admin.sq_phys);
    wr64(REG_ACQ, admin.cq_phys);
    /* EN, komut seti NVM, 4 KiB sayfa, SQ kaydi 64 (2^6), CQ kaydi 16 (2^4) bayt */
    wr32(REG_CC, CC_EN | (6u << 16) | (4u << 20));
    for (uint32_t t = 0; !(rd32(REG_CSTS) & (CSTS_RDY | CSTS_CFS)) && t < timeout_ms; t++) sleep_ms(1);
    if (!(rd32(REG_CSTS) & CSTS_RDY)) { printf("nvme: denetleyici açılmadı\n"); return false; }

    /* Kesme: MSI-X ilk girdisi (yonetim ve G/C kuyrugu ortak) */
    int port = port_create();
    if (port >= 0 && irq_bind_msi(port) >= 0) irq_port = port;
    else printf("nvme: kesme yok, yoklama ile çalışılacak\n");

    /* Denetleyiciyi tanı */
    if (identify(1, 0) < 0) { printf("nvme: IDENTIFY başarısız\n"); return false; }
    memcpy(model, dma + OFF_IDENT + 24, 40);
    trim(model, 40);
    uint8_t mdts = dma[OFF_IDENT + 77];                 /* en buyuk aktarim: 2^mdts sayfa */
    if (mdts && mdts < 5) max_pages = 1u << mdts;
    uint32_t nn = *(uint32_t *)(dma + OFF_IDENT + 516); /* ad alani sayisi */

    /* G/C kuyruklari: once tamamlanma, sonra gonderim kuyrugu */
    setup_queue(&io, 1, OFF_IOSQ, OFF_IOCQ);
    struct sqe c = { 0 };
    c.cdw0 = ADM_CREATE_CQ;
    c.prp1 = io.cq_phys;
    c.cdw10 = (QSIZE - 1) << 16 | io.id;
    c.cdw11 = (irq_port >= 0 ? (1u << 1) : 0) | 1;      /* kesme acik (vektor 0), bitisik */
    if (submit(&admin, &c, NULL) < 0) { printf("nvme: G/C tamamlanma kuyruğu açılamadı\n"); return false; }
    memset(&c, 0, sizeof c);
    c.cdw0 = ADM_CREATE_SQ;
    c.prp1 = io.sq_phys;
    c.cdw10 = (QSIZE - 1) << 16 | io.id;
    c.cdw11 = (uint32_t)io.id << 16 | 1;                /* bagli CQ, bitisik */
    if (submit(&admin, &c, NULL) < 0) { printf("nvme: G/C gönderim kuyruğu açılamadı\n"); return false; }

    /* Ad alanlari: her biri bir disk */
    for (uint32_t ns = 1; ns <= nn && ns <= 32 && disk_count < MAX_DISKS; ns++) {
        if (identify(0, ns) < 0) continue;
        uint64_t nsze = *(uint64_t *)(dma + OFF_IDENT);
        if (!nsze) continue;                            /* bos ad alani */
        uint8_t flbas = dma[OFF_IDENT + 26] & 0xF;
        uint32_t lbaf = *(uint32_t *)(dma + OFF_IDENT + 128 + 4 * flbas);
        uint32_t lbads = (lbaf >> 16) & 0xFF;
        if (lbads != 9) { printf("nvme: ad alanı %u: %u baytlık sektör desteklenmiyor\n", ns, 1u << lbads); continue; }
        disks[disk_count++] = (struct disk){ ns, nsze, -1 };
    }
    return true;
}

/* ---- Istemciler ---- */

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
    if (c->pid) { mem_unmap(c->va); handle_close(c->handle); }
    c->pid = 0;
    void *va = mem_map(h);
    if ((long)va < 0) { handle_close(h); return (long)va; }
    for (long off = 0; off < size; off += PAGE) c->phys[off / PAGE] = (uint64_t)mem_phys(h, (size_t)off);
    c->pid = pid; c->handle = h; c->va = va; c->size = (uint64_t)size;
    return 0;
}

/* Okuma/yazma: istemci tamponunun [off, off + count * 512) araligi. Buyuk istekler
 * MDTS sinirina gore parcalanir. */
static long transfer(struct disk *d, struct client *c, uint64_t lba, uint64_t count, uint64_t off, bool write) {
    if (!c) return -E_BADF;
    if (count == 0 || count > BLK_MAX_SECTORS) return -E_INVAL;
    if (lba + count > d->sectors || lba + count < lba) return -E_INVAL;
    if (off + count * SECTOR > c->size || off % 4) return -E_INVAL;
    while (count) {
        /* bu parcada kac sektor: ilk sayfadaki kisim + (max_pages - 1) tam sayfa */
        uint64_t first = PAGE - (off % PAGE);
        uint64_t room = first + (uint64_t)(max_pages - 1) * PAGE;
        uint64_t n = count * SECTOR <= room ? count : room / SECTOR;
        uint64_t len = n * SECTOR;

        struct sqe cmd = { 0 };
        cmd.cdw0 = write ? IO_WRITE : IO_READ;
        cmd.nsid = d->nsid;
        cmd.prp1 = c->phys[off / PAGE] + off % PAGE;
        uint64_t rest = len > first ? len - first : 0;   /* ilk sayfadan sonra kalan */
        uint64_t next = (off / PAGE) + 1;
        if (rest > 0 && rest <= PAGE) {
            cmd.prp2 = c->phys[next];
        } else if (rest > PAGE) {                        /* PRP listesi */
            uint64_t *list = (uint64_t *)(dma + OFF_PRP);
            int k = 0;
            for (uint64_t r = 0; r < rest; r += PAGE) list[k++] = c->phys[next + r / PAGE];
            cmd.prp2 = dma_phys + OFF_PRP;
        }
        cmd.cdw10 = (uint32_t)lba;
        cmd.cdw11 = (uint32_t)(lba >> 32);
        cmd.cdw12 = (uint32_t)(n - 1);
        int r = submit(&io, &cmd, NULL);
        if (r < 0) return r;
        lba += n; off += len; count -= n;
    }
    return 0;
}

static long flush(struct disk *d) {
    struct sqe cmd = { 0 };
    cmd.cdw0 = IO_FLUSH;
    cmd.nsid = d->nsid;
    return submit(&io, &cmd, NULL);
}

int main(int argc, char **argv) {
    storage_wait(argc, argv);                          /* once SATA diskleri numara alsin */
    if (!init_controller()) return 1;
    if (disk_count == 0) printf("nvme: %s: kullanılabilir ad alanı yok\n", model);

    int port = port_create();
    if (port < 0) return 1;
    for (int i = 0; i < disk_count; i++) {
        disks[i].number = disk_register(port);
        if (disks[i].number < 0) { printf("nvme: disk adı alınamadı\n"); return 1; }
        printf("nvme: disk%d: %s (ad alanı %u), %lu MiB\n", disks[i].number, model, disks[i].nsid,
               (unsigned long)(disks[i].sectors / 2048));
    }
    storage_ready("nvme", port);

    struct ipc_msg m;
    int reply = IPC_NO_HANDLE;
    for (;;) {
        if (port_reply_wait(reply, &m, port) < 0) { reply = IPC_NO_HANDLE; continue; }
        reply = m.reply;
        long r;
        int di = (int)m.arg[BLK_ARG_DISK];
        struct disk *d = NULL;
        for (int i = 0; i < disk_count; i++) if (disks[i].number == di) d = &disks[i];
        if (!d && m.type != BLK_ATTACH) m.type = 0;
        switch (m.type) {
        case BLK_INFO:
            r = (long)d->sectors;
            m.arg[1] = SECTOR;
            msg_set_text(&m, model);
            break;
        case BLK_ATTACH:  r = attach(m.sender, m.cap); m.cap = IPC_NO_HANDLE; break;
        case BLK_READ:    r = transfer(d, find_client(m.sender), (uint64_t)m.arg[0], (uint64_t)m.arg[1], (uint64_t)m.arg[2], false); break;
        case BLK_WRITE:   r = transfer(d, find_client(m.sender), (uint64_t)m.arg[0], (uint64_t)m.arg[1], (uint64_t)m.arg[2], true); break;
        case BLK_FLUSH:   r = flush(d); break;
        case 0:           r = -E_NOENT; break;
        default:          r = -E_NOSYS; break;
        }
        if (m.cap >= 0) handle_close(m.cap);
        m.cap = IPC_NO_HANDLE;
        m.reply = IPC_NO_HANDLE;
        m.arg[0] = r;
        if (m.type != BLK_INFO) m.length = 0;
    }
}

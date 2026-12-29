/* ahci - SATA disk surucusu (AHCI). Kullanici alaninda calisir!
 *
 * AHCI, SATA disklerle konusan denetleyicinin standart arayuzudur:
 *  - Denetleyicinin yazmaclari bellekte bir bolgededir (PCI BAR5, "ABAR").
 *    Cekirdek bu bolgeyi bizim adres alanimiza esler (mmio_map).
 *  - Diske komutlar bellekteki tablolarla verilir: "komut listesi" -> "komut
 *    tablosu" -> icinde ATA komutu (FIS) ve verinin nereye yazilacagini soyleyen
 *    PRDT girdileri. Denetleyici veriyi islemciye sormadan dogrudan bellege
 *    yazar/okur (DMA). Bu yuzden tablolarin fiziksel adreslerini bilmemiz gerekir.
 *  - Komut bitince denetleyici kesme (MSI) gonderir; cekirdek bunu portumuza
 *    mesaj olarak iletir.
 *
 * Her SATA disk ilk bos "diskN" adiyla kaydolur (hepsi ayni porta; istekteki
 * arg3 = N diski secer). Bitince "ahci-hazir" adini alir: sonraki disk suruculeri
 * (NVMe, USB) bunu bekler ki disk numaralari her acilista ayni olsun. Istemciler BLK_* isteklerini gonderir (pyos/block.h). */
#include <pyos.h>
#include <pyos/block.h>

/* ---- HBA (denetleyici) yazmaclari ---- */
#define HBA_CAP   0x00
#define HBA_GHC   0x04
#define HBA_IS    0x08
#define HBA_PI    0x0C
#define GHC_HR    (1u << 0)      /* denetleyiciyi sifirla */
#define GHC_IE    (1u << 1)      /* kesmeler acik */
#define GHC_AE    (1u << 31)     /* AHCI kipi */

/* ---- Port yazmaclari (port i: 0x100 + i * 0x80) ---- */
#define PX_CLB    0x00
#define PX_CLBU   0x04
#define PX_FB     0x08
#define PX_FBU    0x0C
#define PX_IS     0x10
#define PX_IE     0x14
#define PX_CMD    0x18
#define PX_TFD    0x20
#define PX_SIG    0x24
#define PX_SSTS   0x28
#define PX_SERR   0x30
#define PX_CI     0x38
#define CMD_ST    (1u << 0)      /* komut isleme acik */
#define CMD_FRE   (1u << 4)      /* gelen FIS'leri al */
#define CMD_FR    (1u << 14)
#define CMD_CR    (1u << 15)
#define IS_TFES   (1u << 30)     /* gorev dosyasi hatasi */
#define TFD_ERR   0x01
#define TFD_DRQ   0x08
#define TFD_BSY   0x80

#define SIG_SATA  0x00000101
#define SIG_ATAPI 0xEB140101

#define ATA_IDENTIFY       0xEC
#define ATA_READ_DMA_EXT   0x25
#define ATA_WRITE_DMA_EXT  0x35
#define ATA_FLUSH_EXT      0xEA

#define MAX_DISKS   4
#define MAX_PRDT    64
#define MAX_CLIENTS 8
#define SECTOR      512

/* Komut listesindeki bir girdi (32 bayt) */
struct cmd_header {
    uint16_t flags;              /* bit 0-4: FIS uzunlugu (dword), bit 6: yazma */
    uint16_t prdtl;              /* PRDT girdi sayisi */
    uint32_t prdbc;              /* aktarilan bayt (denetleyici yazar) */
    uint32_t ctba, ctbau;        /* komut tablosunun fiziksel adresi */
    uint32_t reserved[4];
};

struct prdt_entry {
    uint32_t dba, dbau;          /* veri tamponunun fiziksel adresi */
    uint32_t reserved;
    uint32_t dbc;                /* bayt sayisi - 1 (bit 31: bitince kesme) */
};

struct cmd_table {
    uint8_t  cfis[64];           /* ATA komutu (FIS) */
    uint8_t  acmd[16];
    uint8_t  reserved[48];
    struct prdt_entry prdt[MAX_PRDT];
};

/* DMA bellegi yerlesimi (fiziksel olarak art arda tek bir nesne) */
#define OFF_CL    0              /* komut listesi: 32 x 32 bayt, 1 KiB hizali */
#define OFF_FIS   1024           /* gelen FIS'ler: 256 bayt hizali */
#define OFF_CT    2048           /* komut tablosu (yuva 0): 128 bayt hizali */
#define OFF_BUF   8192           /* tanimlama (IDENTIFY) gibi ic islemler icin tampon */
#define DMA_SIZE  (8192 + 4096)

struct disk {
    int                port;
    volatile uint32_t *regs;
    uint8_t           *dma;      /* sanal adres */
    uint64_t           dma_phys;
    uint64_t           sectors;
    int                number;   /* diskN */
    char               model[41];
};

struct client {
    uint64_t  pid;               /* 0: bos */
    int       handle;
    uint8_t  *va;
    uint64_t  size;
    uint64_t  phys[256];         /* tamponun her sayfasinin fiziksel adresi (en fazla 1 MiB) */
};

static volatile uint8_t *abar;
static struct disk       disks[MAX_DISKS];
static int               disk_count;
static struct client     clients[MAX_CLIENTS];
static int               irq_port = -1;   /* kesmeler buraya gelir (yoksa yoklama) */

static inline uint32_t hba_read(uint32_t off)              { return *(volatile uint32_t *)(abar + off); }
static inline void     hba_write(uint32_t off, uint32_t v) { *(volatile uint32_t *)(abar + off) = v; }
static inline uint32_t px_read(struct disk *d, uint32_t off)              { return d->regs[off / 4]; }
static inline void     px_write(struct disk *d, uint32_t off, uint32_t v) { d->regs[off / 4] = v; }

/* Bir bitin degismesini bekle (en fazla ~1 sn) */
static int wait_clear(struct disk *d, uint32_t off, uint32_t mask) {
    for (int i = 0; i < 1000; i++) {
        if (!(px_read(d, off) & mask)) return 0;
        sleep_ms(1);
    }
    return -1;
}

static void port_stop(struct disk *d) {
    px_write(d, PX_CMD, px_read(d, PX_CMD) & ~CMD_ST);
    wait_clear(d, PX_CMD, CMD_CR);
    px_write(d, PX_CMD, px_read(d, PX_CMD) & ~CMD_FRE);
    wait_clear(d, PX_CMD, CMD_FR);
}

static void port_start(struct disk *d) {
    wait_clear(d, PX_CMD, CMD_CR);
    px_write(d, PX_CMD, px_read(d, PX_CMD) | CMD_FRE);
    px_write(d, PX_CMD, px_read(d, PX_CMD) | CMD_ST);
}

/* Komut bitene kadar bekle: kesme varsa mesajini, yoksa yoklayarak. */
static int wait_command(struct disk *d) {
    long start = uptime_ms();
    bool armed = false;
    int err = 0;
    for (long spins = 0; ; spins++) {
        uint32_t is = px_read(d, PX_IS);
        if (is & IS_TFES) { px_write(d, PX_IS, is); err = -E_IO; break; }
        if (!(px_read(d, PX_CI) & 1)) { px_write(d, PX_IS, is); break; }
        if (uptime_ms() - start > 30000) { err = -E_TIMEDOUT; break; }   /* disk cevap vermiyor */
        if (irq_port >= 0) {
            /* Kesme kaybolursa sonsuza kadar uyumamak icin 50 ms'de bir de bak */
            if (!armed) { timer_set(irq_port, 50, 50); armed = true; }
            struct ipc_msg m;
            port_recv(irq_port, &m);
            hba_write(HBA_IS, hba_read(HBA_IS));          /* denetleyici seviyesinde de temizle */
        } else if (spins > 100) {
            yield();
        }
    }
    if (armed) timer_set(irq_port, 0, 0);
    if (err) return err;
    if (px_read(d, PX_TFD) & TFD_ERR) return -E_IO;
    return 0;
}

/* Yuva 0'a bir ATA komutu hazirla ve calistir. Veri parcalari (fiziksel adres, uzunluk). */
struct chunk { uint64_t phys; uint32_t len; };

static int run_command(struct disk *d, uint8_t cmd, uint64_t lba, uint16_t count,
                       bool write, const struct chunk *chunks, int nchunks) {
    if (nchunks > MAX_PRDT) return -E_INVAL;
    struct cmd_header *h = (struct cmd_header *)(d->dma + OFF_CL);
    struct cmd_table  *t = (struct cmd_table *)(d->dma + OFF_CT);
    memset(h, 0, sizeof *h);
    memset(t, 0, sizeof(struct cmd_table));

    h->flags = 5 | (write ? (1u << 6) : 0);              /* H2D FIS 5 dword */
    h->prdtl = (uint16_t)nchunks;
    uint64_t ct_phys = d->dma_phys + OFF_CT;
    h->ctba  = (uint32_t)ct_phys;
    h->ctbau = (uint32_t)(ct_phys >> 32);
    for (int i = 0; i < nchunks; i++) {
        t->prdt[i].dba  = (uint32_t)chunks[i].phys;
        t->prdt[i].dbau = (uint32_t)(chunks[i].phys >> 32);
        t->prdt[i].dbc  = (chunks[i].len - 1) | (i == nchunks - 1 ? (1u << 31) : 0);
    }

    uint8_t *f = t->cfis;                                /* Register H2D FIS */
    f[0] = 0x27;
    f[1] = 0x80;                                         /* bu bir komut */
    f[2] = cmd;
    f[4] = (uint8_t)lba;  f[5] = (uint8_t)(lba >> 8);  f[6] = (uint8_t)(lba >> 16);
    f[7] = 0x40;                                         /* LBA kipi */
    f[8] = (uint8_t)(lba >> 24); f[9] = (uint8_t)(lba >> 32); f[10] = (uint8_t)(lba >> 40);
    f[12] = (uint8_t)count; f[13] = (uint8_t)(count >> 8);

    /* Disk mesgulse bekle */
    for (int i = 0; i < 100000 && (px_read(d, PX_TFD) & (TFD_BSY | TFD_DRQ)); i++) yield();
    __sync_synchronize();
    px_write(d, PX_IS, 0xFFFFFFFF);
    px_write(d, PX_CI, 1);
    return wait_command(d);
}

static void ata_string(char *out, const uint16_t *words, int nwords) {
    for (int i = 0; i < nwords; i++) { out[2 * i] = (char)(words[i] >> 8); out[2 * i + 1] = (char)words[i]; }
    int n = nwords * 2;
    out[n] = '\0';
    while (n > 0 && out[n - 1] == ' ') out[--n] = '\0';
}

/* 0: disk hazir, 1: SATA disk degil (orn. CD), -1: hata */
static int init_disk(struct disk *d) {
    int h = mem_create(DMA_SIZE, MEM_CONTIGUOUS);
    if (h < 0) return -1;
    d->dma = mem_map(h);
    d->dma_phys = (uint64_t)mem_phys(h, 0);
    if ((long)d->dma < 0 || (long)d->dma_phys < 0) return -1;

    port_stop(d);
    uint64_t cl = d->dma_phys + OFF_CL, fb = d->dma_phys + OFF_FIS;
    px_write(d, PX_CLB, (uint32_t)cl);  px_write(d, PX_CLBU, (uint32_t)(cl >> 32));
    px_write(d, PX_FB,  (uint32_t)fb);  px_write(d, PX_FBU,  (uint32_t)(fb >> 32));
    px_write(d, PX_SERR, 0xFFFFFFFF);
    px_write(d, PX_IS, 0xFFFFFFFF);
    px_write(d, PX_IE, irq_port >= 0 ? 0x7800002Fu : 0); /* tamamlanma ve hata kesmeleri */
    port_start(d);

    /* Aygit kendini tanitan ilk FIS'i gonderince imza (SIG) dolar. */
    for (int i = 0; i < 500 && (px_read(d, PX_TFD) & TFD_BSY); i++) sleep_ms(1);
    uint32_t sig = px_read(d, PX_SIG);
    if (sig != SIG_SATA) {                                /* CD/DVD (ATAPI) vb.: bizim isimiz degil */
        port_stop(d);
        mem_unmap(d->dma);
        handle_close(h);
        return 1;
    }

    struct chunk c = { d->dma_phys + OFF_BUF, SECTOR };
    if (run_command(d, ATA_IDENTIFY, 0, 0, false, &c, 1) < 0) return -1;
    uint16_t *id = (uint16_t *)(d->dma + OFF_BUF);
    if (id[83] & (1u << 10))                             /* 48 bit LBA destegi */
        d->sectors = (uint64_t)id[100] | (uint64_t)id[101] << 16 | (uint64_t)id[102] << 32 | (uint64_t)id[103] << 48;
    else
        d->sectors = (uint64_t)id[60] | (uint64_t)id[61] << 16;
    ata_string(d->model, id + 27, 20);
    return 0;
}

static bool init_controller(void) {
    struct pci_info info;
    if (pci_info(&info) < 0) { printf("ahci: aygıt bilgisi alınamadı\n"); return false; }
    if (!info.bar_size[5] || info.bar_io[5]) { printf("ahci: ABAR (BAR5) yok\n"); return false; }
    abar = mmio_map(info.bar[5], info.bar_size[5]);
    if ((long)abar < 0) { printf("ahci: ABAR eşlenemedi (%ld)\n", (long)abar); return false; }

    /* Bellek erisimi ve veri yolu yoneticiligi (DMA) acik olsun */
    pci_write(0x04, 2, (uint32_t)pci_read(0x04, 2) | (1u << 1) | (1u << 2));

    hba_write(HBA_GHC, hba_read(HBA_GHC) | GHC_AE);
    hba_write(HBA_GHC, hba_read(HBA_GHC) | GHC_HR);      /* temiz bir baslangic icin sifirla */
    for (int i = 0; i < 1000 && (hba_read(HBA_GHC) & GHC_HR); i++) sleep_ms(1);
    hba_write(HBA_GHC, hba_read(HBA_GHC) | GHC_AE);

    int port = port_create();
    if (port >= 0 && irq_bind_msi(port) >= 0) {
        irq_port = port;
        hba_write(HBA_IS, 0xFFFFFFFF);
        hba_write(HBA_GHC, hba_read(HBA_GHC) | GHC_IE);
    } else {
        printf("ahci: MSI kesmesi yok, yoklama ile çalışılacak\n");
    }

    uint32_t pi = hba_read(HBA_PI);
    for (int i = 0; i < 32 && disk_count < MAX_DISKS; i++) {
        if (!(pi & (1u << i))) continue;
        struct disk *d = &disks[disk_count];
        d->port = i;
        d->regs = (volatile uint32_t *)(abar + 0x100 + i * 0x80);
        uint32_t ssts = px_read(d, PX_SSTS);
        if ((ssts & 0xF) != 3 || ((ssts >> 8) & 0xF) != 1) continue;    /* bagli ve etkin degil */
        int r = init_disk(d);
        if (r == 0) disk_count++;
        else if (r < 0) printf("ahci: port %d başlatılamadı\n", i);
    }
    return true;
}

/* ---- Istemciler ve istekler ---- */

static struct client *find_client(uint64_t pid) {
    for (int i = 0; i < MAX_CLIENTS; i++) if (clients[i].pid == pid) return &clients[i];
    return NULL;
}

static long attach(uint64_t pid, int h) {
    if (h < 0) return -E_BADF;
    long size = mem_size(h);
    if (size <= 0 || size > (long)sizeof(clients[0].phys) / 8 * 4096) { handle_close(h); return -E_INVAL; }
    struct client *c = find_client(pid);
    if (!c) {
        static int victim;
        for (int i = 0; i < MAX_CLIENTS && !c; i++) if (!clients[i].pid) c = &clients[i];
        if (!c) c = &clients[victim++ % MAX_CLIENTS];      /* dolu: en eskisini birak */
    }
    if (c->pid) { mem_unmap(c->va); handle_close(c->handle); }
    c->pid = 0;
    void *va = mem_map(h);
    if ((long)va < 0) { handle_close(h); return (long)va; }
    for (long off = 0; off < size; off += 4096) c->phys[off / 4096] = (uint64_t)mem_phys(h, (size_t)off);
    c->pid = pid; c->handle = h; c->va = va; c->size = (uint64_t)size;
    return 0;
}

/* Istemci tamponunun [off, off+len) araligini sayfa sinirlarinda parcala. */
static int make_chunks(struct client *c, uint64_t off, uint64_t len, struct chunk *out) {
    int n = 0;
    while (len) {
        uint64_t in_page = 4096 - (off & 4095);
        uint32_t l = (uint32_t)(len < in_page ? len : in_page);
        uint64_t phys = c->phys[off / 4096] + (off & 4095);
        if (n > 0 && out[n - 1].phys + out[n - 1].len == phys) out[n - 1].len += l;   /* bitisikse birlestir */
        else { if (n >= MAX_PRDT) return -1; out[n++] = (struct chunk){ phys, l }; }
        off += l; len -= l;
    }
    return n;
}

static long transfer(struct disk *d, struct client *c, uint64_t lba, uint64_t count, uint64_t off, bool write) {
    if (!c) return -E_BADF;
    if (count == 0 || count > BLK_MAX_SECTORS) return -E_INVAL;
    if (lba + count > d->sectors || lba + count < lba) return -E_INVAL;
    if (off + count * SECTOR > c->size || off % 2) return -E_INVAL;
    struct chunk chunks[MAX_PRDT];
    int n = make_chunks(c, off, count * SECTOR, chunks);
    if (n < 0) return -E_INVAL;
    return run_command(d, write ? ATA_WRITE_DMA_EXT : ATA_READ_DMA_EXT, lba, (uint16_t)count, write, chunks, n);
}

int main(int argc, char **argv) {
    storage_wait(argc, argv);
    if (!init_controller()) return 1;
    for (int i = 0; i < disk_count; i++)
        printf("ahci: port %d: %s, %lu MiB\n", disks[i].port, disks[i].model,
               (unsigned long)(disks[i].sectors / 2048));
    if (disk_count == 0) printf("ahci: bağlı SATA disk yok\n");

    int port = port_create();
    if (port < 0) return 1;
    for (int i = 0; i < disk_count; i++) {
        disks[i].number = disk_register(port);
        if (disks[i].number < 0) { printf("ahci: disk adı alınamadı\n"); return 1; }
    }
    storage_ready("ahci", port);              /* disk olmasa da: sonrakiler beklemesin */

    struct ipc_msg m;
    int reply = IPC_NO_HANDLE;
    for (;;) {
        if (port_reply_wait(reply, &m, port) < 0) { reply = IPC_NO_HANDLE; continue; }
        reply = m.reply;
        long r;
        int di = (int)m.arg[BLK_ARG_DISK];
        struct disk *d = NULL;
        for (int i = 0; i < disk_count; i++) if (disks[i].number == di) d = &disks[i];
        if (!d && m.type != BLK_ATTACH) m.type = 0;      /* boyle disk yok */
        switch (m.type) {
        case BLK_INFO:
            r = (long)d->sectors;
            m.arg[1] = SECTOR;
            msg_set_text(&m, d->model);
            break;
        case BLK_ATTACH:  r = attach(m.sender, m.cap); m.cap = IPC_NO_HANDLE; break;
        case BLK_READ:    r = transfer(d, find_client(m.sender), (uint64_t)m.arg[0], (uint64_t)m.arg[1], (uint64_t)m.arg[2], false); break;
        case BLK_WRITE:   r = transfer(d, find_client(m.sender), (uint64_t)m.arg[0], (uint64_t)m.arg[1], (uint64_t)m.arg[2], true); break;
        case BLK_FLUSH:   r = run_command(d, ATA_FLUSH_EXT, 0, 0, false, NULL, 0); break;
        case 0:           r = -E_NOENT; break;
        default:          r = -E_NOSYS; break;
        }
        if (m.cap >= 0) handle_close(m.cap);           /* beklenmeyen tutamaklari biriktirme */
        m.cap = IPC_NO_HANDLE;
        m.reply = IPC_NO_HANDLE;
        m.arg[0] = r;
        if (m.type != BLK_INFO) m.length = 0;
    }
}

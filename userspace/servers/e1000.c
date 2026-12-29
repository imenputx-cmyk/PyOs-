/* e1000 - Intel gigabit ag karti surucusu (82574L "e1000e", 82540EM "e1000" ve benzerleri).
 *
 * Kart, gelen ve giden cerceveler icin bellekte birer "tanimlayici halkasi"
 * kullanir. Her tanimlayici (16 bayt) bir tamponun fiziksel adresini tutar:
 *  - Alma (RX): bos tamponlari halkaya koyariz. Kart cerceve gelince tampona
 *    yazar, tanimlayicinin "bitti" (DD) bitini kurar ve kesme gonderir.
 *  - Gonderme (TX): cerceveyi tampona koyup tanimlayiciyi doldururuz, "kuyruk"
 *    (TDT) yazmacini ilerletiriz; kart gonderip DD bitini kurar.
 * Halkanin "bas"ini kart, "kuyruk"unu biz ilerletiriz.
 *
 * "ag-karti" adiyla kaydolur; protokol pyos/net.h'de. */
#include <pyos.h>
#include <pyos/net.h>

/* ---- Yazmaclar ---- */
#define REG_CTRL    0x0000
#define REG_STATUS  0x0008
#define REG_EERD    0x0014
#define REG_ICR     0x00C0       /* kesme sebebi (okununca silinir) */
#define REG_IMS     0x00D0       /* kesme maskesi: ac */
#define REG_IMC     0x00D8       /* kesme maskesi: kapat */
#define REG_RCTL    0x0100
#define REG_TCTL    0x0400
#define REG_TIPG    0x0410
#define REG_RDBAL   0x2800
#define REG_RDBAH   0x2804
#define REG_RDLEN   0x2808
#define REG_RDH     0x2810
#define REG_RDT     0x2818
#define REG_RDTR    0x2820
#define REG_TDBAL   0x3800
#define REG_TDBAH   0x3804
#define REG_TDLEN   0x3808
#define REG_TDH     0x3810
#define REG_TDT     0x3818
#define REG_MTA     0x5200
#define REG_RAL0    0x5400
#define REG_RAH0    0x5404

#define CTRL_SLU    (1u << 6)    /* baglantiyi kur */
#define CTRL_RST    (1u << 26)
#define STATUS_LU   (1u << 1)    /* baglanti var */
#define RCTL_EN     (1u << 1)
#define RCTL_MPE    (1u << 4)    /* coklu yayin (multicast) cercevelerinin hepsini al (IPv6 komsu bulma) */
#define RCTL_BAM    (1u << 15)   /* yayin (broadcast) cerceveleri al */
#define RCTL_SECRC  (1u << 26)   /* sondaki CRC'yi at */
#define TCTL_EN     (1u << 1)
#define TCTL_PSP    (1u << 3)    /* kisa cerceveleri doldur */
#define ICR_TXDW    (1u << 0)
#define ICR_LSC     (1u << 2)    /* baglanti durumu degisti */
#define ICR_RXDMT0  (1u << 4)
#define ICR_RXO     (1u << 6)
#define ICR_RXT0    (1u << 7)    /* cerceve geldi */

#define TX_EOP      (1u << 0)
#define TX_IFCS     (1u << 1)
#define TX_RS       (1u << 3)
#define DESC_DD     (1u << 0)
#define RX_EOP      (1u << 1)

#define RX_COUNT    128
#define TX_COUNT    64
#define BUF_SIZE    2048

struct rx_desc { uint64_t addr; uint16_t length, csum; uint8_t status, errors; uint16_t special; };
struct tx_desc { uint64_t addr; uint16_t length; uint8_t cso, cmd, status, css; uint16_t special; };

/* DMA bellegi: halkalar ve tamponlar (fiziksel olarak art arda) */
#define OFF_RXD   0
#define OFF_TXD   (RX_COUNT * 16)
#define OFF_RXBUF 4096
#define OFF_TXBUF (OFF_RXBUF + RX_COUNT * BUF_SIZE)
#define DMA_SIZE  (OFF_TXBUF + TX_COUNT * BUF_SIZE)

static volatile uint8_t *regs;
static uint8_t          *dma;
static uint64_t          dma_phys;
static volatile struct rx_desc *rxd;
static volatile struct tx_desc *txd;
static uint32_t          rx_next, tx_next;
static uint64_t          mac;
static bool              link_up;
static char              card_name[40];

static struct nic_shared *shared;        /* ag sunucusuyla ortak bellek */
static int                shared_h = -1;
static uint32_t           shared_slot;    /* siradaki rx yuvasi */
static int                subscriber = -1;
static uint64_t           owner;          /* paylasilan bellegi veren surec */

static inline uint32_t rd(uint32_t off)             { return *(volatile uint32_t *)(regs + off); }
static inline void     wr(uint32_t off, uint32_t v) { *(volatile uint32_t *)(regs + off) = v; }

static const struct { uint16_t id; const char *name; } known[] = {
    { 0x100E, "Intel 82540EM (e1000)" }, { 0x100F, "Intel 82545EM (e1000)" },
    { 0x10D3, "Intel 82574L (e1000e)" }, { 0x153A, "Intel I217-LM" }, { 0x10EA, "Intel 82577LM" },
};

static void notify(uint32_t type, int64_t arg) {
    if (subscriber < 0) return;
    struct ipc_msg m;
    msg_init(&m, type);
    m.arg[0] = arg;
    if (port_send_nb(subscriber, &m) == -E_PIPE) { handle_close(subscriber); subscriber = -1; }
}

static bool init_card(void) {
    struct pci_info info;
    if (pci_info(&info) < 0) return false;
    if (info.vendor != 0x8086) { printf("e1000: desteklenmeyen ağ kartı (%04x:%04x)\n", info.vendor, info.device); return false; }
    for (size_t i = 0; i < sizeof known / sizeof known[0]; i++)
        if (known[i].id == info.device) strncpy_safe(card_name, known[i].name, sizeof card_name);
    if (!card_name[0]) snprintf(card_name, sizeof card_name, "Intel %04x", info.device);
    if (!info.bar_size[0] || info.bar_io[0]) { printf("e1000: BAR0 yok\n"); return false; }
    regs = mmio_map(info.bar[0], 0x10000 < info.bar_size[0] ? 0x10000 : info.bar_size[0]);
    if ((long)regs < 0) { printf("e1000: yazmaçlar eşlenemedi\n"); return false; }
    pci_write(0x04, 2, (uint32_t)pci_read(0x04, 2) | (1u << 1) | (1u << 2));   /* bellek + DMA */

    /* Sifirla; sifirlamada kart MAC adresini EEPROM'dan RAL0/RAH0'a yukler */
    wr(REG_IMC, 0xFFFFFFFF);
    wr(REG_CTRL, rd(REG_CTRL) | CTRL_RST);
    sleep_ms(10);
    for (int i = 0; i < 100 && (rd(REG_CTRL) & CTRL_RST); i++) sleep_ms(1);
    wr(REG_IMC, 0xFFFFFFFF);
    rd(REG_ICR);
    uint32_t ral = rd(REG_RAL0), rah = rd(REG_RAH0);
    mac = (uint64_t)ral | (uint64_t)(rah & 0xFFFF) << 32;
    if (!mac) { printf("e1000: MAC adresi okunamadı\n"); return false; }
    wr(REG_RAH0, rah | (1u << 31));                         /* adres gecerli */
    for (int i = 0; i < 128; i++) wr(REG_MTA + i * 4, 0);   /* coklu yayin tablosu bos */
    wr(REG_CTRL, (rd(REG_CTRL) | CTRL_SLU) & ~(1u << 3));   /* baglanti kur, LRST kapali */

    int h = mem_create(DMA_SIZE, MEM_CONTIGUOUS);
    if (h < 0) { printf("e1000: DMA belleği yok\n"); return false; }
    dma = mem_map(h);
    dma_phys = (uint64_t)mem_phys(h, 0);
    if ((long)dma < 0 || (long)dma_phys < 0) return false;
    memset(dma, 0, OFF_RXBUF);
    rxd = (volatile struct rx_desc *)(dma + OFF_RXD);
    txd = (volatile struct tx_desc *)(dma + OFF_TXD);

    for (int i = 0; i < RX_COUNT; i++) rxd[i].addr = dma_phys + OFF_RXBUF + (uint64_t)i * BUF_SIZE;
    wr(REG_RDBAL, (uint32_t)(dma_phys + OFF_RXD));
    wr(REG_RDBAH, (uint32_t)((dma_phys + OFF_RXD) >> 32));
    wr(REG_RDLEN, RX_COUNT * 16);
    wr(REG_RDH, 0);
    wr(REG_RDT, RX_COUNT - 1);                              /* hepsi kartin */
    wr(REG_RDTR, 0);
    wr(REG_RCTL, RCTL_EN | RCTL_MPE | RCTL_BAM | RCTL_SECRC);          /* 2048 baytlik tamponlar */

    for (int i = 0; i < TX_COUNT; i++) { txd[i].addr = dma_phys + OFF_TXBUF + (uint64_t)i * BUF_SIZE; txd[i].status = DESC_DD; }
    wr(REG_TDBAL, (uint32_t)(dma_phys + OFF_TXD));
    wr(REG_TDBAH, (uint32_t)((dma_phys + OFF_TXD) >> 32));
    wr(REG_TDLEN, TX_COUNT * 16);
    wr(REG_TDH, 0);
    wr(REG_TDT, 0);
    wr(REG_TIPG, 0x0060200A);
    wr(REG_TCTL, TCTL_EN | TCTL_PSP | (0x0F << 4) | (0x3F << 12));
    link_up = (rd(REG_STATUS) & STATUS_LU) != 0;
    return true;
}

/* Gelen cerceveleri ortak bellege tasi */
static void receive(void) {
    bool any = false;
    while (rxd[rx_next].status & DESC_DD) {
        volatile struct rx_desc *d = &rxd[rx_next];
        uint32_t len = d->length;
        if (shared && (d->status & RX_EOP) && !d->errors && len <= NIC_SLOT_SIZE) {
            if (shared->rx_len[shared_slot] == 0) {          /* yuva bos: koy */
                memcpy(shared->rx[shared_slot], dma + OFF_RXBUF + (size_t)rx_next * BUF_SIZE, len);
                __sync_synchronize();
                shared->rx_len[shared_slot] = len;
                shared_slot = (shared_slot + 1) % NIC_SLOTS;
                any = true;
            }                                                /* dolu: sunucu yetismiyor, cerceve duser */
        }
        d->status = 0;
        wr(REG_RDT, rx_next);                                /* tamponu karta geri ver */
        rx_next = (rx_next + 1) % RX_COUNT;
    }
    if (any) notify(NIC_EV_RX, 0);
}

static long transmit(uint32_t len) {
    if (!shared || len < 14 || len > 1518) return -E_INVAL;
    volatile struct tx_desc *d = &txd[tx_next];
    for (int i = 0; !(d->status & DESC_DD); i++) {           /* halka dolu: kart gondersin */
        if (i > 1000) return -E_AGAIN;
        yield();
    }
    memcpy(dma + OFF_TXBUF + (size_t)tx_next * BUF_SIZE, shared->tx, len);
    d->length = (uint16_t)len;
    d->cmd = TX_EOP | TX_IFCS | TX_RS;
    d->status = 0;
    __sync_synchronize();
    tx_next = (tx_next + 1) % TX_COUNT;
    wr(REG_TDT, tx_next);
    return 0;
}

static long attach(uint64_t pid, int h) {
    if (h < 0) return -E_BADF;
    if (mem_size(h) < (long)sizeof(struct nic_shared)) { handle_close(h); return -E_INVAL; }
    void *va = mem_map(h);
    if ((long)va < 0) { handle_close(h); return (long)va; }
    if (shared) { mem_unmap(shared); handle_close(shared_h); }
    shared = va; shared_h = h; shared_slot = 0; owner = pid;
    return 0;
}

int main(void) {
    if (!init_card()) return 0;                              /* bu kart bizim degil: sessizce cik */
    int port = port_create();
    if (port < 0) return 1;
    if (irq_bind_msi(port) < 0) { printf("e1000: kesme bağlanamadı (MSI yok)\n"); return 1; }
    wr(REG_IMS, ICR_RXT0 | ICR_RXO | ICR_RXDMT0 | ICR_LSC | ICR_TXDW);
    printf("e1000: %s, MAC %02x:%02x:%02x:%02x:%02x:%02x, bağlantı %s\n", card_name,
           (unsigned)(mac & 0xFF), (unsigned)(mac >> 8 & 0xFF), (unsigned)(mac >> 16 & 0xFF),
           (unsigned)(mac >> 24 & 0xFF), (unsigned)(mac >> 32 & 0xFF), (unsigned)(mac >> 40 & 0xFF),
           link_up ? "var" : "yok");
    if (name_register("ag-karti", port) < 0) { printf("e1000: kayıt başarısız\n"); return 1; }

    for (;;) {
        struct ipc_msg m;
        if (port_recv(port, &m) < 0) continue;
        if (m.type == IPC_TYPE_IRQ) {
            uint32_t icr = rd(REG_ICR);                      /* okumak kesmeyi onaylar */
            if (icr & ICR_LSC) {
                bool up = (rd(REG_STATUS) & STATUS_LU) != 0;
                if (up != link_up) { link_up = up; notify(NIC_EV_LINK, up); }
            }
            receive();
            continue;
        }
        long r;
        switch (m.type) {
        case NIC_INFO:
            r = 0;
            m.arg[0] = (int64_t)mac;
            m.arg[1] = link_up;
            break;
        case NIC_ATTACH:    r = attach(m.sender, m.cap); m.cap = IPC_NO_HANDLE; break;
        case NIC_SUBSCRIBE:
            if (subscriber >= 0) handle_close(subscriber);
            subscriber = m.cap; m.cap = IPC_NO_HANDLE; r = 0;
            break;
        case NIC_SEND:      r = m.sender == owner ? transmit((uint32_t)m.arg[0]) : -E_PERM; break;
        default:            r = -E_NOSYS; break;
        }
        if (m.cap >= 0) handle_close(m.cap);
        if (m.reply >= 0) {
            struct ipc_msg resp;
            msg_init(&resp, m.type);
            resp.arg[0] = r; resp.arg[1] = m.arg[1];
            if (m.type == NIC_INFO) { resp.arg[0] = m.arg[0]; msg_set_text(&resp, card_name); }
            ipc_reply(&m, &resp);
        }
        receive();                                           /* kesme kacmis olabilir */
    }
}

/* rtl8139 - Realtek RTL8139 ag karti surucusu (10/100 Mbit, cok yaygin, QEMU'da
 * "-nic user,model=rtl8139").
 *
 * Kart e1000'den basittir:
 *  - Alma: kart gelen cerceveleri tek bir buyuk halka tampona (32 KiB) art arda
 *    yazar. Her cercevenin basinda 4 baytlik bir baslik vardir (durum, uzunluk).
 *    Biz okudukca "CAPR" yazmacini ilerletiriz.
 *  - Gonderme: 4 sabit gonderme yuvasi vardir. Cerceveyi yuvanin tamponuna koyup
 *    adresini ve uzunlugunu yazinca kart gonderir; bitince durum yazmacinda
 *    "OWN" bitini kurar.
 * Bu kartin MSI kesmesi yoktur. Eski tip PCI kesmesinin (INTx) hangi hatta
 * baglandigini bulmak ACPI tablolarini (AML) yorumlamayi gerektirir; bu yuzden
 * surucu karti yoklar (polling): trafik varken her 1 ms'de, yokken her 10 ms'de.
 *
 * e1000 gibi "ag-karti" adiyla kaydolur; protokol pyos/net.h'de. */
#include <pyos.h>
#include <pyos/net.h>

/* ---- Yazmaclar ---- */
#define REG_IDR0    0x00         /* MAC adresi */
#define REG_MAR0    0x08         /* coklu yayin filtresi */
#define REG_TSD0    0x10         /* gonderme durumu, 4 tane (4'er bayt) */
#define REG_TSAD0   0x20         /* gonderme tamponu adresi, 4 tane */
#define REG_RBSTART 0x30         /* alma halkasi adresi */
#define REG_CR      0x37
#define REG_CAPR    0x38         /* okudugumuz yer (-16) */
#define REG_IMR     0x3C
#define REG_ISR     0x3E
#define REG_TCR     0x40
#define REG_RCR     0x44
#define REG_9346CR  0x50
#define REG_CONFIG1 0x52
#define REG_MSR     0x58
#define REG_BMSR    0x64

#define CR_BUFE     (1u << 0)    /* alma halkasi bos */
#define CR_TE       (1u << 2)
#define CR_RE       (1u << 3)
#define CR_RST      (1u << 4)
#define ISR_ROK     (1u << 0)
#define ISR_RER     (1u << 1)
#define ISR_TOK     (1u << 2)
#define ISR_TER     (1u << 3)
#define ISR_RXOVW   (1u << 4)
#define ISR_LINK    (1u << 5)
#define ISR_FOVW    (1u << 6)
#define TSD_OWN     (1u << 13)   /* kart tamponla isini bitirdi */
#define TSD_TOK     (1u << 15)
#define RCR_APM     (1u << 1)    /* bize gelenler */
#define RCR_AM      (1u << 2)    /* coklu yayin */
#define RCR_AB      (1u << 3)    /* yayin */
#define RCR_WRAP    (1u << 7)    /* halkanin sonunda bolme, tasir (tampon fazladan yer ayirir) */
#define RCR_MXDMA   (7u << 8)
#define RCR_32K     (2u << 11)
#define RCR_NOTHR   (7u << 13)
#define RX_OK       (1u << 0)
#define BMSR_LINK   (1u << 2)
#define MSR_LINKB   (1u << 2)    /* 1: baglanti YOK */

#define RX_LEN      32768
#define TX_SLOTS    4
#define TX_BUF      2048

/* DMA bellegi: alma halkasi (+ tasma payi), sonra gonderme tamponlari */
#define OFF_RX      0
#define OFF_TX      (RX_LEN + 16 + 2048)
#define DMA_SIZE    (OFF_TX + TX_SLOTS * TX_BUF)

static volatile uint8_t *regs;
static uint8_t          *dma;
static uint64_t          dma_phys;
static uint32_t          rx_off, tx_next;
static bool              tx_busy[TX_SLOTS];
static uint64_t          mac;
static bool              link_up;
static char              card_name[40];
static uint64_t          rx_frames;

static struct nic_shared *shared;        /* ag sunucusuyla ortak bellek */
static int                shared_h = -1;
static uint32_t           shared_slot;
static int                subscriber = -1;
static uint64_t           owner;

static inline uint8_t  rd8(uint32_t o)               { return *(volatile uint8_t *)(regs + o); }
static inline uint16_t rd16(uint32_t o)              { return *(volatile uint16_t *)(regs + o); }
static inline uint32_t rd32(uint32_t o)              { return *(volatile uint32_t *)(regs + o); }
static inline void     wr8(uint32_t o, uint8_t v)    { *(volatile uint8_t *)(regs + o) = v; }
static inline void     wr16(uint32_t o, uint16_t v)  { *(volatile uint16_t *)(regs + o) = v; }
static inline void     wr32(uint32_t o, uint32_t v)  { *(volatile uint32_t *)(regs + o) = v; }

static void notify(uint32_t type, int64_t arg) {
    if (subscriber < 0) return;
    struct ipc_msg m;
    msg_init(&m, type);
    m.arg[0] = arg;
    if (port_send_nb(subscriber, &m) == -E_PIPE) { handle_close(subscriber); subscriber = -1; }
}

static bool read_link(void) { return (rd16(REG_BMSR) & BMSR_LINK) || !(rd8(REG_MSR) & MSR_LINKB); }

static bool init_card(void) {
    struct pci_info info;
    if (pci_info(&info) < 0) return false;
    if (info.vendor != 0x10EC || (info.device != 0x8139 && info.device != 0x8138)) {
        printf("rtl8139: desteklenmeyen ağ kartı (%04x:%04x)\n", info.vendor, info.device);
        return false;
    }
    snprintf(card_name, sizeof card_name, "Realtek RTL8139");
    int bar = -1;                                /* BAR0 G/C portlari, BAR1 ayni yazmaclar bellekte */
    for (int i = 0; i < PCI_BAR_COUNT && bar < 0; i++)
        if (info.bar_size[i] >= 0x100 && !info.bar_io[i]) bar = i;
    if (bar < 0) { printf("rtl8139: bellek eşlemeli yazmaç alanı yok\n"); return false; }
    regs = mmio_map(info.bar[bar], 0x100);
    if ((long)regs < 0) { printf("rtl8139: yazmaçlar eşlenemedi\n"); return false; }
    pci_write(0x04, 2, (uint32_t)pci_read(0x04, 2) | (1u << 1) | (1u << 2));   /* bellek + DMA */

    wr8(REG_CONFIG1, 0);                         /* uykudan uyandir */
    wr8(REG_CR, CR_RST);                         /* sifirla */
    for (int i = 0; i < 100 && (rd8(REG_CR) & CR_RST); i++) sleep_ms(1);
    if (rd8(REG_CR) & CR_RST) { printf("rtl8139: kart sıfırlanamadı\n"); return false; }
    for (int i = 0; i < 6; i++) mac |= (uint64_t)rd8(REG_IDR0 + i) << (8 * i);
    if (!mac) { printf("rtl8139: MAC adresi okunamadı\n"); return false; }

    int h = mem_create(DMA_SIZE, MEM_CONTIGUOUS);
    if (h < 0) { printf("rtl8139: DMA belleği yok\n"); return false; }
    dma = mem_map(h);
    dma_phys = (uint64_t)mem_phys(h, 0);
    if ((long)dma < 0 || (long)dma_phys < 0) return false;
    if (dma_phys + DMA_SIZE > 0x100000000ull) { printf("rtl8139: DMA belleği 4 GiB'ın üstünde\n"); return false; }
    memset(dma, 0, DMA_SIZE);

    wr32(REG_RBSTART, (uint32_t)(dma_phys + OFF_RX));
    for (int i = 0; i < TX_SLOTS; i++) wr32(REG_TSAD0 + i * 4, (uint32_t)(dma_phys + OFF_TX + (uint64_t)i * TX_BUF));
    wr32(REG_MAR0, 0xFFFFFFFF);                  /* coklu yayinlarin hepsi (ag sunucusu ayiklar) */
    wr32(REG_MAR0 + 4, 0xFFFFFFFF);
    wr8(REG_CR, CR_RE | CR_TE);
    wr32(REG_RCR, RCR_APM | RCR_AM | RCR_AB | RCR_WRAP | RCR_MXDMA | RCR_32K | RCR_NOTHR);
    wr32(REG_TCR, 3u << 24 | 6u << 8);          /* standart cerceve araligi, 1024 baytlik DMA */
    wr16(REG_CAPR, (uint16_t)(0 - 16));
    wr16(REG_IMR, 0);                            /* kesme yok: yokluyoruz */
    wr16(REG_ISR, 0xFFFF);
    rx_off = 0;
    link_up = read_link();
    return true;
}

/* Halkadaki cerceveleri ortak bellege tasi */
static bool receive(void) {
    bool any = false, seen = false;
    for (int guard = 0; guard < 256 && !(rd8(REG_CR) & CR_BUFE); guard++) {
        uint8_t *p = dma + OFF_RX + rx_off;
        uint16_t status = (uint16_t)(p[0] | p[1] << 8), len = (uint16_t)(p[2] | p[3] << 8);
        if (!(status & RX_OK) || len < 64 || len > 1522) {
            /* bozuk baslik: alicinin yeniden baslatilmasi gerekir */
            printf("rtl8139: bozuk çerçeve başlığı (durum %04x, boy %u), alıcı sıfırlanıyor\n", status, len);
            wr8(REG_CR, CR_TE);
            wr8(REG_CR, CR_RE | CR_TE);
            wr32(REG_RCR, RCR_APM | RCR_AM | RCR_AB | RCR_WRAP | RCR_MXDMA | RCR_32K | RCR_NOTHR);
            rx_off = 0;
            wr16(REG_CAPR, (uint16_t)(0 - 16));
            break;
        }
        seen = true;
        uint32_t flen = len - 4u;                /* sondaki CRC haric */
        if (shared && shared->rx_len[shared_slot] == 0) {
            memcpy(shared->rx[shared_slot], p + 4, flen);   /* WRAP: cerceve halkanin sonunda bolunmez */
            __sync_synchronize();
            shared->rx_len[shared_slot] = flen;
            shared_slot = (shared_slot + 1) % NIC_SLOTS;
            any = true;
        }                                        /* dolu: sunucu yetismiyor, cerceve duser */
        rx_frames++;
        rx_off = (rx_off + len + 4 + 3) & ~3u;
        rx_off %= RX_LEN;
        wr16(REG_CAPR, (uint16_t)(rx_off - 16));
    }
    if (any) notify(NIC_EV_RX, 0);
    return seen;
}

static long transmit(uint32_t len) {
    if (!shared || len < 14 || len > 1514) return -E_INVAL;
    uint32_t i = tx_next;
    for (int n = 0; tx_busy[i] && !(rd32(REG_TSD0 + i * 4) & TSD_OWN); n++) {   /* yuva dolu */
        if (n > 1000) return -E_AGAIN;
        yield();
    }
    uint8_t *buf = dma + OFF_TX + (size_t)i * TX_BUF;
    memcpy(buf, shared->tx, len);
    if (len < 60) { memset(buf + len, 0, 60 - len); len = 60; }   /* kart kisa cerceveyi doldurmaz */
    __sync_synchronize();
    wr32(REG_TSD0 + i * 4, len);                 /* OWN=0: kart gondersin */
    tx_busy[i] = true;
    tx_next = (i + 1) % TX_SLOTS;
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

/* Yoklama hizi: trafik varken 1 ms, 50 ms boyunca bir sey olmazsa 10 ms */
static int  port;
static int  period;
static long last_activity;

static void set_period(int ms) {
    if (ms == period) return;
    timer_set(port, (uint64_t)ms, (uint64_t)ms);
    period = ms;
}

static void poll_card(void) {
    uint16_t isr = rd16(REG_ISR);
    if (isr) wr16(REG_ISR, isr);                 /* yazmak siler */
    if (isr & ISR_LINK) {
        bool up = read_link();
        if (up != link_up) { link_up = up; notify(NIC_EV_LINK, up); printf("rtl8139: bağlantı %s\n", up ? "var" : "yok"); }
    }
    bool busy = receive() || (isr & (ISR_TOK | ISR_ROK));
    long now = uptime_ms();
    if (busy) { last_activity = now; set_period(1); }
    else if (now - last_activity > 50) set_period(10);
}

int main(void) {
    if (!init_card()) return 0;                  /* bu kart bizim degil: sessizce cik */
    port = port_create();
    if (port < 0) return 1;
    printf("rtl8139: %s, MAC %02x:%02x:%02x:%02x:%02x:%02x, bağlantı %s\n", card_name,
           (unsigned)(mac & 0xFF), (unsigned)(mac >> 8 & 0xFF), (unsigned)(mac >> 16 & 0xFF),
           (unsigned)(mac >> 24 & 0xFF), (unsigned)(mac >> 32 & 0xFF), (unsigned)(mac >> 40 & 0xFF),
           link_up ? "var" : "yok");
    if (name_register("ag-karti", port) < 0) { printf("rtl8139: kayıt başarısız (başka bir ağ kartı var)\n"); return 0; }
    set_period(1);
    last_activity = uptime_ms();

    for (;;) {
        struct ipc_msg m;
        if (port_recv(port, &m) < 0) continue;
        if (m.type == IPC_TYPE_TIMER) { poll_card(); continue; }
        if (m.type == IPC_TYPE_IRQ) continue;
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
        case NIC_SEND:
            r = m.sender == owner ? transmit((uint32_t)m.arg[0]) : -E_PERM;
            last_activity = uptime_ms();         /* cevap gelecek: hizli yokla */
            set_period(1);
            break;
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
    }
}

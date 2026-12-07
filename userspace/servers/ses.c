/* ses - Intel HD Audio (HDA) ses surucusu. Kullanici alaninda calisir.
 *
 * HDA'da iki parca vardir:
 *  - Denetleyici (PCI aygiti): bellekteki ses orneklerini DMA ile okuyup baglantiya
 *    gonderir. Ornekler bir "halka" tampondadir; tamponun parcalari bir tanim
 *    listesinde (BDL) yazilidir. Denetleyici sonuna gelince basa doner.
 *  - Kodek (ayri bir yonga): sayisal ornekleri sese cevirir. Kodek bir "dugum"
 *    agacidir: DAC (sayisal -> analog), karistirici, secici, cikis ucu (pin: hoparlor,
 *    kulaklik, hat cikisi). Kodege "fiil" (verb) denen kucuk komutlar CORB halkasiyla
 *    gonderilir, cevaplar RIRB halkasindan okunur.
 * Surucu acilista kodegi tarar, her cikis ucundan geriye dogru bir DAC'a giden yolu
 * bulur ve yol uzerindeki her seyi acar (guc, ses duzeyi, sessizden cikarma).
 *
 * Programlar "ses" adiyla bulur (pyos/sound.h). Gelen ornekler 16 bit stereo'ya
 * cevrilip halkaya yazilir; halka bosaldikca sira bekleyen veriye gelir. */
#include <pyos.h>
#include <pyos/sound.h>

/* ---- Denetleyici yazmaclari ---- */
#define GCAP      0x00
#define GCTL      0x08
#define STATESTS  0x0E
#define INTCTL    0x20
#define CORBLBASE 0x40
#define CORBUBASE 0x44
#define CORBWP    0x48
#define CORBRP    0x4A
#define CORBCTL   0x4C
#define CORBSIZE  0x4E
#define RIRBLBASE 0x50
#define RIRBUBASE 0x54
#define RIRBWP    0x58
#define RINTCNT   0x5A
#define RIRBCTL   0x5C
#define RIRBSTS   0x5D
#define RIRBSIZE  0x5E

/* Akis (stream) tanimlayicisi yazmaclari, sd_base'e gore */
#define SD_CTL0   0x00
#define SD_CTL2   0x02
#define SD_STS    0x03
#define SD_LPIB   0x04           /* tamponda su an okunan yer */
#define SD_CBL    0x08           /* halka boyu */
#define SD_LVI    0x0C           /* son tanim numarasi */
#define SD_FMT    0x12
#define SD_BDPL   0x18
#define SD_BDPU   0x1C

/* ---- DMA bellegi ---- */
#define OFF_CORB  0x0000
#define OFF_RIRB  0x0400
#define OFF_BDL   0x1000
#define OFF_RING  0x2000
#define RING_SIZE 0x10000        /* 64 KiB: 48 kHz stereo'da ~0.34 saniye */
#define NBDL      8
#define DMA_SIZE  (OFF_RING + RING_SIZE)
#define GUARD     4096           /* denetleyicinin onden okudugu kisma yazma */
#define STREAM_TAG 1

/* Dugum turleri */
#define W_OUT     0
#define W_MIXER   2
#define W_SELECT  3
#define W_PIN     4

struct widget {
    uint8_t  type, nconn;
    uint32_t caps, pincaps, config;
    uint8_t  conn[16];
};

static volatile uint8_t *regs;
static uint8_t  *dma;
static uint64_t  dma_phys;
static uint32_t *corb;
static volatile uint64_t *rirb;
static uint16_t  corb_wp, rirb_rp, corb_entries, rirb_entries;
static int       codec = -1, afg;
static struct widget w[128];
static uint32_t  sd_base;
static int       dacs[8], ndacs;
static char      card_name[64];
static char      outputs[96];

static inline uint8_t  r8(uint32_t o)  { return *(volatile uint8_t *)(regs + o); }
static inline uint16_t r16(uint32_t o) { return *(volatile uint16_t *)(regs + o); }
static inline uint32_t r32(uint32_t o) { return *(volatile uint32_t *)(regs + o); }
static inline void w8(uint32_t o, uint8_t v)   { *(volatile uint8_t *)(regs + o) = v; }
static inline void w16(uint32_t o, uint16_t v) { *(volatile uint16_t *)(regs + o) = v; }
static inline void w32(uint32_t o, uint32_t v) { *(volatile uint32_t *)(regs + o) = v; }

/* ================= Kodek komutlari ================= */
static long codec_cmd(int nid, uint32_t v) {
    uint32_t c = (uint32_t)codec << 28 | (uint32_t)nid << 20 | (v & 0xFFFFF);
    corb_wp = (uint16_t)((corb_wp + 1) % corb_entries);
    corb[corb_wp] = c;
    __sync_synchronize();
    w16(CORBWP, corb_wp);
    long start = uptime_ms();
    for (int spin = 0; ; spin++) {
        uint16_t wp = (uint16_t)(r16(RIRBWP) & 0xFF) % rirb_entries;
        while (rirb_rp != wp) {
            rirb_rp = (uint16_t)((rirb_rp + 1) % rirb_entries);
            uint64_t e = rirb[rirb_rp];
            w8(RIRBSTS, 0x05);                   /* cevap bayragini sil: siradaki komut islensin */
            if ((e >> 32) & 0x10) continue;      /* istenmemis cevap (orn. kulaklik takildi) */
            return (long)(uint32_t)e;
        }
        if (uptime_ms() - start > 200) return -E_TIMEDOUT;
        if (spin > 50) yield();
    }
}
static long verb12(int nid, uint32_t verb, uint32_t payload) { return codec_cmd(nid, verb << 8 | (payload & 0xFF)); }
static long verb4(int nid, uint32_t verb, uint32_t payload)  { return codec_cmd(nid, verb << 16 | (payload & 0xFFFF)); }
static uint32_t param(int nid, uint32_t p) { long r = verb12(nid, 0xF00, p); return r < 0 ? 0 : (uint32_t)r; }

/* ================= Kodegi tarama ================= */
static void read_connections(int nid) {
    struct widget *x = &w[nid];
    uint32_t cl = param(nid, 0x0E);
    bool lng = cl & 0x80;
    int len = (int)(cl & 0x7F), per = lng ? 2 : 4, bits = lng ? 16 : 8;
    uint32_t resp = 0, prev = 0;
    x->nconn = 0;
    for (int i = 0; i < len; i++) {
        if (i % per == 0) { long r = verb12(nid, 0xF02, (uint32_t)i); resp = r < 0 ? 0 : (uint32_t)r; }
        uint32_t e = (resp >> ((i % per) * bits)) & (lng ? 0xFFFFu : 0xFFu);
        bool range = e & (lng ? 0x8000u : 0x80u);
        e &= lng ? 0x7FFFu : 0x7Fu;
        if (range && prev) {                     /* aralik: onceki numaradan buna kadar */
            for (uint32_t n = prev + 1; n <= e && x->nconn < 16; n++) x->conn[x->nconn++] = (uint8_t)n;
        } else if (x->nconn < 16 && e < 128) x->conn[x->nconn++] = (uint8_t)e;
        prev = e;
    }
}

static int  path[8], path_idx[8], path_len;

/* Cikis ucundan DAC'a giden yolu ara (derinlik oncelikli) */
static bool find_path(int nid, int depth) {
    if (nid <= 0 || nid >= 128) return false;
    path[depth] = nid;
    struct widget *x = &w[nid];
    if (x->type == W_OUT && depth > 0) { path_len = depth + 1; return true; }
    if (depth >= 6) return false;
    if (depth > 0 && x->type != W_MIXER && x->type != W_SELECT) return false;
    for (int i = 0; i < x->nconn; i++) {
        if (find_path(x->conn[i], depth + 1)) { path_idx[depth] = i; return true; }
    }
    return false;
}

static uint32_t amp_caps(int nid, bool out) {
    uint32_t c = (w[nid].caps & (1u << 3)) ? param(nid, out ? 0x12 : 0x0D) : 0;
    return c ? c : param(afg, out ? 0x12 : 0x0D);
}

static void unmute(int nid, bool out, int index) {
    uint32_t caps = amp_caps(nid, out);
    uint32_t gain = caps & 0x7F;                 /* 0 dB noktasi */
    verb4(nid, 0x3, (out ? 0x8000u : 0x4000u) | 0x3000u | (uint32_t)index << 8 | gain);
}

static const char *device_name(uint32_t config) {
    switch ((config >> 20) & 0xF) {
    case 0: return "hat çıkışı";
    case 1: return "hoparlör";
    case 2: return "kulaklık";
    case 4: return "S/PDIF";
    case 5: return "dijital çıkış";
    default: return "çıkış";
    }
}

static void setup_path(void) {
    int pin = path[0];
    for (int k = 0; k < path_len; k++) {
        int nid = path[k];
        struct widget *x = &w[nid];
        verb12(nid, 0x705, 0);                   /* guc: D0 (tam acik) */
        if (k < path_len - 1) {                  /* sonraki dugume giden giris */
            if (x->type == W_MIXER) { if (x->caps & (1u << 1)) unmute(nid, false, path_idx[k]); }
            else if (x->nconn > 1) verb12(nid, 0x701, (uint32_t)path_idx[k]);
        }
        if (x->caps & (1u << 2)) unmute(nid, true, 0);
        if (x->type == W_OUT) {
            bool known = false;
            for (int i = 0; i < ndacs; i++) if (dacs[i] == nid) known = true;
            if (!known && ndacs < 8) dacs[ndacs++] = nid;
        }
    }
    uint32_t dev = (w[pin].config >> 20) & 0xF;
    verb12(pin, 0x707, 0x40u | (dev == 2 ? 0x80u : 0u));   /* cikisi ac (+ kulaklik yukselteci) */
    if (w[pin].pincaps & (1u << 16)) verb12(pin, 0x70C, 2); /* harici yukselteci (EAPD) ac */
}

static bool scan_codec(int c) {
    codec = c;
    uint32_t sub = param(0, 0x04);
    int start = (int)((sub >> 16) & 0xFF), count = (int)(sub & 0xFF);
    afg = 0;
    for (int n = start; n < start + count; n++) if ((param(n, 0x05) & 0xFF) == 1) { afg = n; break; }
    if (!afg) return false;
    verb12(afg, 0x705, 0);
    sleep_ms(10);
    sub = param(afg, 0x04);
    start = (int)((sub >> 16) & 0xFF); count = (int)(sub & 0xFF);
    memset(w, 0, sizeof w);
    for (int n = start; n < start + count && n < 128; n++) {
        struct widget *x = &w[n];
        x->caps = param(n, 0x09);
        x->type = (uint8_t)((x->caps >> 20) & 0xF);
        if (x->type == W_PIN) {
            x->pincaps = param(n, 0x0C);
            long r = verb12(n, 0xF1C, 0);
            x->config = r < 0 ? 0 : (uint32_t)r;
        }
        if (x->caps & (1u << 8)) read_connections(n);
    }
    /* Butun bagli cikis uclarini (hoparlor, kulaklik, hat) ayni akisa bagla */
    ndacs = 0; outputs[0] = 0;
    static const int prefer[] = { 1, 2, 0, -1 };
    for (int p = 0; p < 4; p++) {
        for (int n = start; n < start + count && n < 128; n++) {
            struct widget *x = &w[n];
            if (x->type != W_PIN || !(x->pincaps & (1u << 4))) continue;   /* cikis yapamaz */
            uint32_t conn = x->config >> 30, dev = (x->config >> 20) & 0xF;
            if (conn == 1) continue;                                       /* bagli degil */
            if (prefer[p] >= 0 ? dev != (uint32_t)prefer[p] : (dev == 0 || dev == 1 || dev == 2)) continue;
            if (!find_path(n, 0)) continue;
            setup_path();
            size_t l = strlen(outputs);
            snprintf(outputs + l, sizeof outputs - l, "%s%s", l ? ", " : "", device_name(x->config));
        }
    }
    return ndacs > 0;
}

/* ================= Denetleyici ================= */
static bool wait8(uint32_t off, uint8_t mask, uint8_t want, int ms) {
    for (int i = 0; i < ms * 10; i++) { if ((r8(off) & mask) == want) return true; sleep_ms(0); yield(); }
    for (int i = 0; i < ms; i++) { if ((r8(off) & mask) == want) return true; sleep_ms(1); }
    return (r8(off) & mask) == want;
}

static bool init_controller(void) {
    struct pci_info info;
    if (pci_info(&info) < 0) { printf("ses: aygıt bilgisi alınamadı\n"); return false; }
    if (!info.bar_size[0] || info.bar_io[0]) { printf("ses: BAR0 yok\n"); return false; }
    regs = mmio_map(info.bar[0], info.bar_size[0] < 0x4000 ? info.bar_size[0] : 0x4000);
    if ((long)regs < 0) { printf("ses: yazmaçlar eşlenemedi\n"); return false; }
    pci_write(0x04, 2, (uint32_t)pci_read(0x04, 2) | (1u << 1) | (1u << 2));
    if (info.vendor == 0x8086) pci_write(0x44, 1, (uint32_t)pci_read(0x44, 1) & ~7u);   /* Intel: trafik sinifi 0 */

    int h = mem_create(DMA_SIZE, MEM_CONTIGUOUS);
    if (h < 0) return false;
    dma = mem_map(h);
    long ph = mem_phys(h, 0);
    if ((long)dma < 0 || ph < 0) return false;
    dma_phys = (uint64_t)ph;
    memset(dma, 0, DMA_SIZE);
    corb = (uint32_t *)(dma + OFF_CORB);
    rirb = (volatile uint64_t *)(dma + OFF_RIRB);

    /* Denetleyiciyi sifirla: CRST 0 sonra 1. Kodekler kendini STATESTS'e yazar. */
    w32(GCTL, r32(GCTL) & ~1u);
    for (int i = 0; i < 100 && (r32(GCTL) & 1); i++) sleep_ms(1);
    sleep_ms(1);
    w32(GCTL, r32(GCTL) | 1u);
    for (int i = 0; i < 100 && !(r32(GCTL) & 1); i++) sleep_ms(1);
    if (!(r32(GCTL) & 1)) { printf("ses: denetleyici sıfırlanamadı\n"); return false; }
    sleep_ms(10);
    uint16_t codecs = r16(STATESTS);
    if (!codecs) { printf("ses: kodek bulunamadı\n"); return false; }
    w32(INTCTL, 0);

    /* CORB (komutlar) ve RIRB (cevaplar) */
    w8(CORBCTL, 0); w8(RIRBCTL, 0);
    wait8(CORBCTL, 2, 0, 10); wait8(RIRBCTL, 2, 0, 10);
    uint8_t cs = r8(CORBSIZE), rs = r8(RIRBSIZE);
    corb_entries = (cs & 0x40) ? 256 : (cs & 0x20) ? 16 : 2;
    rirb_entries = (rs & 0x40) ? 256 : (rs & 0x20) ? 16 : 2;
    w8(CORBSIZE, (uint8_t)((cs & ~3u) | (corb_entries == 256 ? 2 : corb_entries == 16 ? 1 : 0)));
    w8(RIRBSIZE, (uint8_t)((rs & ~3u) | (rirb_entries == 256 ? 2 : rirb_entries == 16 ? 1 : 0)));
    w32(CORBLBASE, (uint32_t)(dma_phys + OFF_CORB)); w32(CORBUBASE, (uint32_t)((dma_phys + OFF_CORB) >> 32));
    w32(RIRBLBASE, (uint32_t)(dma_phys + OFF_RIRB)); w32(RIRBUBASE, (uint32_t)((dma_phys + OFF_RIRB) >> 32));
    w16(CORBRP, 0x8000);                         /* okuma yerini sifirla */
    for (int i = 0; i < 10 && !(r16(CORBRP) & 0x8000); i++) sleep_ms(1);
    w16(CORBRP, 0);
    for (int i = 0; i < 10 && (r16(CORBRP) & 0x8000); i++) sleep_ms(1);
    w16(CORBWP, 0); corb_wp = 0;
    w16(RIRBWP, 0x8000); rirb_rp = 0;
    w16(RINTCNT, 1);
    w8(CORBCTL, 2);                              /* calistir */
    w8(RIRBCTL, 3);                              /* DMA + cevap bayragi */

    uint16_t gcap = r16(GCAP);
    uint32_t iss = (gcap >> 8) & 0xF, oss = (gcap >> 12) & 0xF;
    if (!oss) { printf("ses: çıkış akışı yok\n"); return false; }
    sd_base = 0x80 + iss * 0x20;

    for (int c = 0; c < 15; c++) {
        if (!(codecs & (1u << c))) continue;
        if (scan_codec(c)) {
            uint32_t id = param(0, 0x00);
            snprintf(card_name, sizeof card_name, "Intel HDA, kodek %04x:%04x", id >> 16, id & 0xFFFF);
            return true;
        }
    }
    printf("ses: ses çıkışı olan kodek yok\n");
    return false;
}

/* ================= Akis ================= */
static bool     running;
static uint32_t last_lpib;
static uint64_t played, written, data_end;
static long     last_progress;
static int      volume = 100;
static uint32_t in_ch, in_bits;

static uint16_t rate_format(uint32_t rate) {
    static const struct { uint32_t rate; uint16_t bits; } t[] = {
        { 8000,  0 << 14 | 0 << 11 | 5 << 8 }, { 11025, 1 << 14 | 0 << 11 | 3 << 8 },
        { 16000, 0 << 14 | 0 << 11 | 2 << 8 }, { 22050, 1 << 14 | 0 << 11 | 1 << 8 },
        { 24000, 0 << 14 | 0 << 11 | 1 << 8 }, { 32000, 0 << 14 | 1 << 11 | 2 << 8 },
        { 44100, 1 << 14 }, { 48000, 0 }, { 88200, 1 << 14 | 1 << 11 }, { 96000, 1 << 11 },
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++)
        if (t[i].rate == rate) return (uint16_t)(t[i].bits | 1u << 4 | 1u);   /* 16 bit, 2 kanal */
    return 0xFFFF;
}

static void stream_stop(void) {
    if (!running) return;
    w8(sd_base + SD_CTL0, 0);
    for (int i = 0; i < 20 && (r8(sd_base + SD_CTL0) & 2); i++) sleep_ms(1);
    for (int i = 0; i < ndacs; i++) verb12(dacs[i], 0x706, 0);
    running = false;
}

static void stream_start(uint16_t fmt) {
    stream_stop();
    w8(sd_base + SD_CTL0, 1);                    /* akisi sifirla */
    for (int i = 0; i < 20 && !(r8(sd_base + SD_CTL0) & 1); i++) sleep_ms(1);
    w8(sd_base + SD_CTL0, 0);
    for (int i = 0; i < 20 && (r8(sd_base + SD_CTL0) & 1); i++) sleep_ms(1);

    uint64_t *bdl = (uint64_t *)(dma + OFF_BDL);
    for (int i = 0; i < NBDL; i++) {             /* adres, boy, bayraklar */
        bdl[i * 2] = dma_phys + OFF_RING + (uint64_t)i * (RING_SIZE / NBDL);
        bdl[i * 2 + 1] = RING_SIZE / NBDL;
    }
    memset(dma + OFF_RING, 0, RING_SIZE);
    w32(sd_base + SD_CBL, RING_SIZE);
    w16(sd_base + SD_LVI, NBDL - 1);
    w16(sd_base + SD_FMT, fmt);
    w32(sd_base + SD_BDPL, (uint32_t)(dma_phys + OFF_BDL));
    w32(sd_base + SD_BDPU, (uint32_t)((dma_phys + OFF_BDL) >> 32));
    w8(sd_base + SD_CTL2, (uint8_t)((r8(sd_base + SD_CTL2) & 0x0F) | STREAM_TAG << 4));
    for (int i = 0; i < ndacs; i++) {
        verb12(dacs[i], 0x706, STREAM_TAG << 4); /* bu DAC akis 1'i calsin */
        verb4(dacs[i], 0x2, fmt);
    }
    w8(sd_base + SD_STS, 0x1C);
    played = written = data_end = 0;
    last_lpib = 0;
    last_progress = uptime_ms();
    w8(sd_base + SD_CTL0, 2);                    /* calistir */
    running = true;
}

static void update_played(void) {
    uint32_t lpib = r32(sd_base + SD_LPIB) % RING_SIZE;
    uint32_t delta = (lpib + RING_SIZE - last_lpib) % RING_SIZE;
    if (delta) last_progress = uptime_ms();
    played += delta;
    last_lpib = lpib;
}

/* in_ch/in_bits bicimindeki ornekleri 16 bit stereo'ya cevirip halkaya yaz */
static void put_frames(const uint8_t *src, uint32_t frames) {
    for (uint32_t i = 0; i < frames; i++) {
        int32_t l, r;
        if (in_bits == 16) {
            l = (int16_t)(src[0] | src[1] << 8);
            r = in_ch == 2 ? (int16_t)(src[2] | src[3] << 8) : l;
        } else {
            l = ((int32_t)src[0] - 128) << 8;
            r = in_ch == 2 ? ((int32_t)src[1] - 128) << 8 : l;
        }
        src += in_ch * in_bits / 8;
        int16_t *dst = (int16_t *)(dma + OFF_RING + written % RING_SIZE);
        dst[0] = (int16_t)(l * volume / 100);
        dst[1] = (int16_t)(r * volume / 100);
        written += 4;
    }
}

/* ================= Istemciler ================= */
struct client { uint64_t pid; int handle; uint8_t *va; uint64_t size; };
static struct client clients[4];
static uint64_t owner;

static struct { bool active; struct ipc_msg req; const uint8_t *src; uint32_t len, done; } pend;
static struct { bool active; struct ipc_msg req; } drain;

static struct client *find_client(uint64_t pid) {
    for (int i = 0; i < 4; i++) if (clients[i].pid == pid) return &clients[i];
    return NULL;
}

static long attach(uint64_t pid, int h) {
    if (h < 0) return -E_BADF;
    long size = mem_size(h);
    if (size <= 0) { handle_close(h); return -E_INVAL; }
    struct client *c = find_client(pid);
    if (!c) {
        for (int i = 0; i < 4 && !c; i++) if (!clients[i].pid || !proc_alive((long)clients[i].pid)) c = &clients[i];
        if (!c) { handle_close(h); return -E_BUSY; }
    }
    if (c->pid) { mem_unmap(c->va); handle_close(c->handle); c->pid = 0; }
    void *va = mem_map(h);
    if ((long)va < 0) { handle_close(h); return (long)va; }
    *c = (struct client){ pid, h, va, (uint64_t)size };
    return 0;
}

static void answer(struct ipc_msg *req, long value) {
    struct ipc_msg r;
    msg_init(&r, req->type);
    r.arg[0] = value;
    ipc_reply(req, &r);
}

static void release(long code) {               /* calmayi birak; bekleyenlere cevap ver */
    stream_stop();
    if (pend.active) { answer(&pend.req, code); pend.active = false; }
    if (drain.active) { answer(&drain.req, code); drain.active = false; }
    owner = 0;
}

/* Halkaya sigdigi kadar veri yaz; bekleyen istekleri bitir */
static void pump(void) {
    if (!running) return;
    update_played();
    if (written < played + 1024) {               /* yetisemedik: araya biraz sessizlik */
        while (written < played + 1024) { *(uint32_t *)(dma + OFF_RING + written % RING_SIZE) = 0; written += 4; }
    }
    uint64_t limit = played + RING_SIZE - GUARD;
    if (pend.active) {
        uint32_t fsize = in_ch * in_bits / 8;
        uint64_t room = limit > written ? (limit - written) / 4 : 0;   /* yazilabilecek cikis cercevesi */
        uint32_t left = (pend.len - pend.done) / fsize;
        uint32_t n = room < left ? (uint32_t)room : left;
        if (n) {
            put_frames(pend.src + pend.done, n);
            pend.done += n * fsize;
            data_end = written;
        }
        if (pend.len - pend.done < fsize) { answer(&pend.req, pend.done); pend.active = false; }
    }
    if (!pend.active) {                          /* veri yoksa onu sessizlikle doldur */
        uint64_t target = played + RING_SIZE / 2;
        if (target > limit) target = limit;
        while (written < target) { *(uint32_t *)(dma + OFF_RING + written % RING_SIZE) = 0; written += 4; }
    }
    if (drain.active && !pend.active && played >= data_end) {
        stream_stop();
        answer(&drain.req, 0);
        drain.active = false;
    }
    if (running && (pend.active || drain.active) && uptime_ms() - last_progress > 2000) {
        printf("ses: denetleyici çalmıyor (konum ilerlemiyor)\n");
        release(-E_IO);
    }
}

static int main_port;
static bool ticking;

static void update_timer(void) {
    bool want = running || owner;
    if (want == ticking) return;
    timer_set(main_port, want ? 10 : 0, want ? 10 : 0);
    ticking = want;
}

static void handle(struct ipc_msg *m) {
    long r = 0;
    bool reply = true;
    struct ipc_msg resp;
    msg_init(&resp, m->type);
    switch (m->type) {
    case SND_INFO:
        msg_set_text(&resp, card_name);
        resp.arg[1] = volume;
        break;
    case SND_ATTACH:
        r = attach(m->sender, m->cap);
        m->cap = IPC_NO_HANDLE;
        break;
    case SND_OPEN: {
        if (owner && owner != m->sender && proc_alive((long)owner)) { r = -E_BUSY; break; }
        uint32_t rate = (uint32_t)m->arg[0], ch = (uint32_t)m->arg[1], bits = (uint32_t)m->arg[2];
        uint16_t fmt = rate_format(rate);
        if (fmt == 0xFFFF || (ch != 1 && ch != 2) || (bits != 8 && bits != 16)) { r = -E_INVAL; break; }
        release(-E_PIPE);
        owner = m->sender; in_ch = ch; in_bits = bits;
        stream_start(fmt);
        break;
    }
    case SND_WRITE: {
        struct client *c = find_client(m->sender);
        uint32_t len = (uint32_t)m->arg[0];
        if (m->sender != owner || !running) { r = -E_BADF; break; }
        if (!c) { r = -E_BADF; break; }
        if (len > c->size || len > SND_BUF_SIZE) { r = -E_INVAL; break; }
        if (pend.active) { r = -E_BUSY; break; }
        pend.active = true; pend.req = *m; pend.src = c->va; pend.len = len; pend.done = 0;
        reply = false;
        pump();
        break;
    }
    case SND_DRAIN:
        if (m->sender != owner || !running) { r = 0; break; }
        if (drain.active) { r = -E_BUSY; break; }
        drain.active = true; drain.req = *m;
        reply = false;
        pump();
        break;
    case SND_CLOSE:
        if (m->sender == owner) release(-E_PIPE);
        break;
    case SND_VOLUME:
        if (m->arg[0] >= 0) volume = m->arg[0] > 100 ? 100 : (int)m->arg[0];
        r = volume;
        break;
    default:
        r = -E_NOSYS;
    }
    if (m->cap >= 0) handle_close(m->cap);
    if (reply) {
        resp.arg[0] = r;
        if (m->reply >= 0) ipc_reply(m, &resp);
    }
}

int main(void) {
    main_port = port_create();
    if (main_port < 0) return 1;
    if (!init_controller()) return 1;
    printf("ses: %s, çıkış: %s\n", card_name, outputs);
    if (name_register("ses", main_port) < 0) { printf("ses: isim kaydı başarısız\n"); return 1; }

    for (;;) {
        update_timer();
        struct ipc_msg m;
        if (port_recv(main_port, &m) < 0) continue;
        if (m.type == IPC_TYPE_TIMER) {
            if (owner && !proc_alive((long)owner)) {   /* calan program kapandi (orn. Ctrl+C) */
                if (pend.active) { handle_close(pend.req.reply); pend.active = false; }
                if (drain.active) { handle_close(drain.req.reply); drain.active = false; }
                release(0);
            }
            pump();
            continue;
        }
        if (m.type == IPC_TYPE_IRQ) continue;
        handle(&m);
    }
}

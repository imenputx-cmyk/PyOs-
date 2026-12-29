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
 * Programlar "ses" adiyla bulur (pyos/sound.h). Ayni anda birkac program ses
 * calabilir: her birinin ornekleri 48 kHz 16 bit stereo'ya cevrilir (yeniden
 * ornekleme), sonra hepsi toplanip (karistirilip) halkaya yazilir. */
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
#define OFF_IN_BDL 0x1800         /* kayit akisinin tanimlari */
#define OFF_IN_RING (OFF_RING + RING_SIZE)
#define DMA_SIZE  (OFF_IN_RING + RING_SIZE)
#define GUARD     4096           /* denetleyicinin onden okudugu kisma yazma */
#define STREAM_TAG 1
#define IN_TAG     2

/* Dugum turleri */
#define W_OUT     0
#define W_IN      1             /* ADC: analogdan sayisala (kayit) */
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
static uint32_t  sd_base, sdi_base;      /* cikis ve giris (kayit) akisi yazmaclari */
static bool      has_in_stream;
static int       adc = -1;                /* kayit yapan ADC (-1: giris yok) */
static char      inputs[32];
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

/* ADC'den giris ucuna giden yol (arada karistirici / secici olabilir) */
static bool find_in_path(int nid, int target, int depth) {
    if (nid <= 0 || nid >= 128 || depth > 6) return false;
    path[depth] = nid;
    if (nid == target && depth > 0) { path_len = depth + 1; return true; }
    struct widget *x = &w[nid];
    if (depth > 0 && x->type != W_MIXER && x->type != W_SELECT) return false;
    for (int i = 0; i < x->nconn; i++)
        if (find_in_path(x->conn[i], target, depth + 1)) { path_idx[depth] = i; return true; }
    return false;
}

static void setup_in_path(void) {
    for (int k = 0; k < path_len; k++) {
        int nid = path[k];
        struct widget *x = &w[nid];
        verb12(nid, 0x705, 0);                   /* guc: D0 */
        if (k < path_len - 1) {
            if (x->type != W_MIXER && x->nconn > 1) verb12(nid, 0x701, (uint32_t)path_idx[k]);
            if (x->caps & (1u << 1)) unmute(nid, false, x->type == W_MIXER || x->type == W_IN ? path_idx[k] : 0);
        }
        if (k > 0 && (x->caps & (1u << 2))) unmute(nid, true, 0);
    }
    int pin = path[path_len - 1];
    verb12(pin, 0x707, 0x20);                    /* ucu giris olarak ac */
    if (w[pin].caps & (1u << 1)) unmute(pin, false, 0);
}

/* Bir kayit girisi sec: once mikrofon, sonra hat girisi, sonra herhangi bir giris */
static void scan_inputs(int start, int count) {
    static const int prefer[] = { 0xA, 0x8, -1 };
    for (int p = 0; p < 3; p++) {
        for (int n = start; n < start + count && n < 128; n++) {
            struct widget *x = &w[n];
            if (x->type != W_PIN || !(x->pincaps & (1u << 5))) continue;    /* giris yapamaz */
            uint32_t conn = x->config >> 30, dev = (x->config >> 20) & 0xF;
            if (conn == 1) continue;
            if (prefer[p] >= 0 ? dev != (uint32_t)prefer[p] : dev == 0xA || dev == 0x8) continue;
            for (int a = start; a < start + count && a < 128; a++) {
                if (w[a].type != W_IN || !find_in_path(a, n, 0)) continue;
                adc = a;
                setup_in_path();
                strncpy_safe(inputs, dev == 0xA ? "mikrofon" : dev == 0x8 ? "hat girişi" : "giriş", sizeof inputs);
                return;
            }
        }
    }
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
    adc = -1; inputs[0] = 0;
    if (ndacs > 0) scan_inputs(start, count);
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
    sdi_base = 0x80;                             /* ilk giris akisi */
    has_in_stream = iss > 0;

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

/* ================= Akis =================
 * Ses karti her zaman 48 kHz, 16 bit stereo calar. Ayni anda en fazla MAX_CLIENTS
 * program ses verebilir: her programin kendi kuyrugu (FIFO) vardir. Gelen ornekler
 * once 48 kHz stereo'ya cevrilip (gerekirse dogrusal aradegerleme ile yeniden
 * orneklenip) kuyruga yazilir. Karistirici (commit) her 10 ms'de kuyruklardan birer
 * cerceve alip toplar, sinirlar ve halkaya yazar. */
#define OUT_RATE    48000
#define OUT_FMT     (1u << 4 | 1u)       /* 48 kHz, 16 bit, 2 kanal */
#define RING_FRAMES (RING_SIZE / 4)
#define GUARD_F     256                  /* denetleyicinin onden okudugu kisim (cerceve) */
#define LEAD_F      4096                 /* halkayi calinan yerin ~85 ms onune kadar doldur */
#define FIFO_FRAMES 16384                /* program basina ~340 ms */
#define MAX_CLIENTS 4

static bool     running;
static uint32_t last_lpib;
static uint64_t played, committed;       /* cerceve olarak */
static uint64_t stop_at;                 /* son akis kapandi: kart buraya kadar sessizlik calip durur */
static long     last_progress;
static int      volume = 100;

static void stream_stop(void) {
    if (!running) return;
    w8(sd_base + SD_CTL0, 0);
    for (int i = 0; i < 20 && (r8(sd_base + SD_CTL0) & 2); i++) sleep_ms(1);
    for (int i = 0; i < ndacs; i++) verb12(dacs[i], 0x706, 0);
    running = false;
}

static void stream_start(void) {
    if (running) return;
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
    w16(sd_base + SD_FMT, OUT_FMT);
    w32(sd_base + SD_BDPL, (uint32_t)(dma_phys + OFF_BDL));
    w32(sd_base + SD_BDPU, (uint32_t)((dma_phys + OFF_BDL) >> 32));
    w8(sd_base + SD_CTL2, (uint8_t)((r8(sd_base + SD_CTL2) & 0x0F) | STREAM_TAG << 4));
    for (int i = 0; i < ndacs; i++) {
        verb12(dacs[i], 0x706, STREAM_TAG << 4); /* bu DAC akis 1'i calsin */
        verb4(dacs[i], 0x2, OUT_FMT);
    }
    w8(sd_base + SD_STS, 0x1C);
    played = committed = 0;
    last_lpib = 0;
    last_progress = uptime_ms();
    w8(sd_base + SD_CTL0, 2);                    /* calistir */
    running = true;
}

static void update_played(void) {
    uint32_t lpib = r32(sd_base + SD_LPIB) % RING_SIZE;
    uint32_t delta = (lpib + RING_SIZE - last_lpib) % RING_SIZE;
    if (delta) last_progress = uptime_ms();
    played += delta / 4;
    last_lpib = lpib - lpib % 4;
}

/* ================= Istemciler ================= */
struct client {
    uint64_t pid;
    int      handle;
    uint8_t *va;
    uint64_t size;
    /* akis */
    bool     open;
    uint32_t ch, bits, fsize;
    uint64_t step, frac;                 /* giris cercevesi / cikis cercevesi, 32.32 sabit nokta */
    int32_t  prev[2], cur[2];            /* aradegerlemedeki iki komsu giris cercevesi */
    int16_t  fifo[FIFO_FRAMES][2];
    uint32_t head, count;
    uint64_t last_out;                   /* son cercevesinin halkadaki yeri (+1) */
    struct { bool active; struct ipc_msg req; uint32_t len, done; } pend;
    struct { bool active; struct ipc_msg req; } drain;
    struct { bool active; struct ipc_msg req; uint32_t len; } rpend;   /* SND_READ */
};
static struct client clients[MAX_CLIENTS];

static struct client *find_client(uint64_t pid) {
    for (int i = 0; i < MAX_CLIENTS; i++) if (clients[i].pid && clients[i].pid == pid) return &clients[i];
    return NULL;
}

static void answer(struct ipc_msg *req, long value) {
    struct ipc_msg r;
    msg_init(&r, req->type);
    r.arg[0] = value;
    ipc_reply(req, &r);
}

static int open_streams(void) {
    int n = 0;
    for (int i = 0; i < MAX_CLIENTS; i++) n += clients[i].open;
    return n;
}

/* Programin akisini kapat. code >= 0: bekleyen isteklere bu cevap verilir;
 * code < 0 ve program olmusse cevap kapilari sadece kapatilir. */
static void close_stream(struct client *c, long code, bool dead) {
    if (c->pend.active) {
        if (dead) handle_close(c->pend.req.reply); else answer(&c->pend.req, code);
        c->pend.active = false;
    }
    if (c->drain.active) {
        if (dead) handle_close(c->drain.req.reply); else answer(&c->drain.req, code);
        c->drain.active = false;
    }
    c->open = false;
    c->count = 0;
    /* Karti hemen durdurma: kartin (ve QEMU'nun) tamponundaki son milisaniyeler de
     * duyulsun, art arda calan sesler arasinda kart durup kalkmasin. */
    if (!open_streams()) stop_at = committed + OUT_RATE / 5;
}

static void rec_stop(struct client *c, bool dead);

static void forget_client(struct client *c) {
    close_stream(c, 0, true);
    rec_stop(c, true);
    mem_unmap(c->va);
    handle_close(c->handle);
    c->pid = 0;
}

static long attach(uint64_t pid, int h) {
    if (h < 0) return -E_BADF;
    long size = mem_size(h);
    if (size <= 0) { handle_close(h); return -E_INVAL; }
    struct client *c = find_client(pid);
    for (int i = 0; i < MAX_CLIENTS && !c; i++) {
        if (clients[i].pid && !proc_alive((long)clients[i].pid)) forget_client(&clients[i]);
        if (!clients[i].pid) c = &clients[i];
    }
    if (!c) { handle_close(h); return -E_BUSY; }   /* cok fazla program ses caliyor */
    void *va = mem_map(h);
    if ((long)va < 0) { handle_close(h); return (long)va; }
    if (c->pid) { close_stream(c, -E_PIPE, false); mem_unmap(c->va); handle_close(c->handle); }
    c->pid = pid; c->handle = h; c->va = va; c->size = (uint64_t)size;
    c->open = false;
    return 0;
}

static long open_stream(struct client *c, uint32_t rate, uint32_t ch, uint32_t bits) {
    if (rate < 4000 || rate > 192000 || (ch != 1 && ch != 2) || (bits != 8 && bits != 16)) return -E_INVAL;
    if (c->open) close_stream(c, -E_PIPE, false);
    c->ch = ch; c->bits = bits; c->fsize = ch * bits / 8;
    c->step = ((uint64_t)rate << 32) / OUT_RATE;
    c->frac = 1ull << 32;                /* ilk cikis cercevesinden once bir giris cercevesi oku */
    c->prev[0] = c->prev[1] = c->cur[0] = c->cur[1] = 0;
    c->head = c->count = 0;
    c->last_out = 0;
    c->open = true;
    stream_start();
    return 0;
}

/* Bekleyen yazmadaki ornekleri 48 kHz stereo'ya cevirip programin kuyruguna koy */
static void fill(struct client *c) {
    if (!c->open || !c->pend.active) return;
    const uint8_t *src = c->va;
    uint32_t len = c->pend.len, done = c->pend.done;
    while (c->count < FIFO_FRAMES) {
        bool out_of_input = false;
        while (c->frac >= 1ull << 32) {          /* bir sonraki giris cercevesine gec */
            if (len - done < c->fsize) { out_of_input = true; break; }
            const uint8_t *p = src + done;
            int32_t l, r;
            if (c->bits == 16) {
                l = (int16_t)(p[0] | p[1] << 8);
                r = c->ch == 2 ? (int16_t)(p[2] | p[3] << 8) : l;
            } else {
                l = ((int32_t)p[0] - 128) << 8;
                r = c->ch == 2 ? ((int32_t)p[1] - 128) << 8 : l;
            }
            done += c->fsize;
            c->prev[0] = c->cur[0]; c->prev[1] = c->cur[1];
            c->cur[0] = l; c->cur[1] = r;
            c->frac -= 1ull << 32;
        }
        if (out_of_input) break;
        int32_t t = (int32_t)(c->frac >> 16);    /* 0..65535 */
        int16_t *o = c->fifo[(c->head + c->count) % FIFO_FRAMES];
        o[0] = (int16_t)(c->prev[0] + (int32_t)(((int64_t)(c->cur[0] - c->prev[0]) * t) >> 16));
        o[1] = (int16_t)(c->prev[1] + (int32_t)(((int64_t)(c->cur[1] - c->prev[1]) * t) >> 16));
        c->count++;
        c->frac += c->step;
    }
    c->pend.done = done;
    if (len - done < c->fsize) {                 /* hepsi kuyrukta: program yenisini hazirlayabilir */
        answer(&c->pend.req, done);
        c->pend.active = false;
    }
}

/* Halkayi calinan yerin LEAD_F onune kadar karisimla doldur */
static void commit(void) {
    if (committed < played + GUARD_F) {          /* yetisemedik: araya sessizlik */
        uint64_t to = played + GUARD_F;
        if (to - committed > RING_FRAMES) committed = to - RING_FRAMES;
        for (; committed < to; committed++) *(uint32_t *)(dma + OFF_RING + committed % RING_FRAMES * 4) = 0;
    }
    uint64_t target = played + LEAD_F;
    for (; committed < target; committed++) {
        int32_t l = 0, r = 0;
        for (int i = 0; i < MAX_CLIENTS; i++) {
            struct client *c = &clients[i];
            if (!c->open || !c->count) continue;
            l += c->fifo[c->head][0];
            r += c->fifo[c->head][1];
            c->head = (c->head + 1) % FIFO_FRAMES;
            c->count--;
            c->last_out = committed + 1;
        }
        l = l * volume / 100;
        r = r * volume / 100;
        if (l > 32767) l = 32767; else if (l < -32768) l = -32768;
        if (r > 32767) r = 32767; else if (r < -32768) r = -32768;
        int16_t *dst = (int16_t *)(dma + OFF_RING + committed % RING_FRAMES * 4);
        dst[0] = (int16_t)l;
        dst[1] = (int16_t)r;
    }
}

/* ================= Kayit =================
 * Giris akisi da 48 kHz, 16 bit stereo calisir; denetleyici ornekleri ikinci halkaya
 * yazar. Her 10 ms'de yeni ornekler programin istedigi hiza cevrilip (dogrusal
 * aradegerleme) kayit kuyruguna konur. SND_READ istenen kadar birikince cevaplanir.
 * Ayni anda tek program kayit yapabilir. */
#define REC_FIFO 32768                   /* cikis hizinda cerceve (~0.7 s ve daha fazla) */

static struct client *rec_client;
static bool     recording;
static uint32_t last_ilpib;
static uint64_t captured, rec_pos;       /* denetleyicinin yazdigi / bizim okudugumuz (cerceve) */
static uint32_t rec_ch, rec_bits, rec_fsize;
static uint64_t rec_step, rec_frac;
static int32_t  rec_prev[2], rec_cur[2];
static int16_t  rec_fifo[REC_FIFO][2];
static uint32_t rec_head, rec_count;
static long     rec_progress;

static void in_stream_stop(void) {
    if (!recording) return;
    w8(sdi_base + SD_CTL0, 0);
    for (int i = 0; i < 20 && (r8(sdi_base + SD_CTL0) & 2); i++) sleep_ms(1);
    verb12(adc, 0x706, 0);
    recording = false;
}

static void in_stream_start(void) {
    w8(sdi_base + SD_CTL0, 1);
    for (int i = 0; i < 20 && !(r8(sdi_base + SD_CTL0) & 1); i++) sleep_ms(1);
    w8(sdi_base + SD_CTL0, 0);
    for (int i = 0; i < 20 && (r8(sdi_base + SD_CTL0) & 1); i++) sleep_ms(1);
    uint64_t *bdl = (uint64_t *)(dma + OFF_IN_BDL);
    for (int i = 0; i < NBDL; i++) {
        bdl[i * 2] = dma_phys + OFF_IN_RING + (uint64_t)i * (RING_SIZE / NBDL);
        bdl[i * 2 + 1] = RING_SIZE / NBDL;
    }
    memset(dma + OFF_IN_RING, 0, RING_SIZE);
    w32(sdi_base + SD_CBL, RING_SIZE);
    w16(sdi_base + SD_LVI, NBDL - 1);
    w16(sdi_base + SD_FMT, OUT_FMT);
    w32(sdi_base + SD_BDPL, (uint32_t)(dma_phys + OFF_IN_BDL));
    w32(sdi_base + SD_BDPU, (uint32_t)((dma_phys + OFF_IN_BDL) >> 32));
    w8(sdi_base + SD_CTL2, (uint8_t)((r8(sdi_base + SD_CTL2) & 0x0F) | IN_TAG << 4));
    verb12(adc, 0x706, IN_TAG << 4);             /* ADC ornekleri akis 2'ye versin */
    verb4(adc, 0x2, OUT_FMT);
    w8(sdi_base + SD_STS, 0x1C);
    captured = rec_pos = 0;
    last_ilpib = 0;
    rec_progress = uptime_ms();
    w8(sdi_base + SD_CTL0, 2);
    recording = true;
}

static long rec_open(struct client *c, uint32_t rate, uint32_t ch, uint32_t bits) {
    if (adc < 0 || !has_in_stream) return -E_NOENT;
    if (rate < 4000 || rate > 192000 || (ch != 1 && ch != 2) || (bits != 8 && bits != 16)) return -E_INVAL;
    if (rec_client && rec_client != c) return -E_BUSY;
    rec_client = c;
    rec_ch = ch; rec_bits = bits; rec_fsize = ch * bits / 8;
    rec_step = ((uint64_t)OUT_RATE << 32) / rate;    /* giris cercevesi basina cikis ilerlemesi */
    rec_frac = 1ull << 32;
    rec_prev[0] = rec_prev[1] = rec_cur[0] = rec_cur[1] = 0;
    rec_head = rec_count = 0;
    if (!recording) in_stream_start();
    return 0;
}

static void rec_stop(struct client *c, bool dead) {
    if (rec_client != c || !c) return;
    if (c->rpend.active) {
        if (dead) handle_close(c->rpend.req.reply); else answer(&c->rpend.req, -E_PIPE);
        c->rpend.active = false;
    }
    rec_client = NULL;
    in_stream_stop();
}

/* Bekleyen SND_READ'i yeterince ornek birikmisse cevapla */
static void rec_deliver(void) {
    struct client *c = rec_client;
    if (!c || !c->rpend.active) return;
    uint32_t want = c->rpend.len / rec_fsize;
    if (want > REC_FIFO / 2) want = REC_FIFO / 2;
    if (rec_count < want) return;
    uint8_t *dst = c->va;
    for (uint32_t i = 0; i < want; i++) {
        int16_t *f = rec_fifo[(rec_head + i) % REC_FIFO];
        int32_t l = f[0], r = f[1];
        if (rec_ch == 1) l = (l + r) / 2;
        if (rec_bits == 16) {
            *dst++ = (uint8_t)l; *dst++ = (uint8_t)(l >> 8);
            if (rec_ch == 2) { *dst++ = (uint8_t)r; *dst++ = (uint8_t)(r >> 8); }
        } else {
            *dst++ = (uint8_t)((l >> 8) + 128);
            if (rec_ch == 2) *dst++ = (uint8_t)((r >> 8) + 128);
        }
    }
    rec_head = (rec_head + want) % REC_FIFO;
    rec_count -= want;
    answer(&c->rpend.req, (long)(want * rec_fsize));
    c->rpend.active = false;
}

static void rec_pump(void) {
    uint32_t lpib = r32(sdi_base + SD_LPIB) % RING_SIZE;
    uint32_t delta = (lpib + RING_SIZE - last_ilpib) % RING_SIZE;
    if (delta) rec_progress = uptime_ms();
    captured += delta / 4;
    last_ilpib = lpib - lpib % 4;
    if (captured - rec_pos > RING_FRAMES - GUARD_F) rec_pos = captured - (RING_FRAMES - GUARD_F);  /* geride kaldik */
    for (; rec_pos < captured; rec_pos++) {
        const int16_t *in = (const int16_t *)(dma + OFF_IN_RING + rec_pos % RING_FRAMES * 4);
        rec_prev[0] = rec_cur[0]; rec_prev[1] = rec_cur[1];
        rec_cur[0] = in[0]; rec_cur[1] = in[1];
        while (rec_frac < 1ull << 32) {          /* bu iki giris cercevesi arasina dusen cikislar */
            int32_t t = (int32_t)(rec_frac >> 16);
            if (rec_count < REC_FIFO) {
                int16_t *o = rec_fifo[(rec_head + rec_count) % REC_FIFO];
                o[0] = (int16_t)(rec_prev[0] + (int32_t)(((int64_t)(rec_cur[0] - rec_prev[0]) * t) >> 16));
                o[1] = (int16_t)(rec_prev[1] + (int32_t)(((int64_t)(rec_cur[1] - rec_prev[1]) * t) >> 16));
                rec_count++;
            }
            rec_frac += rec_step;
        }
        rec_frac -= 1ull << 32;
    }
    rec_deliver();
    if (rec_client && rec_client->rpend.active && uptime_ms() - rec_progress > 2000) {
        printf("ses: kayıt ilerlemiyor (denetleyici örnek vermiyor)\n");
        answer(&rec_client->rpend.req, -E_IO);
        rec_client->rpend.active = false;
    }
}

static void pump(void) {
    if (recording) rec_pump();
    if (!running) return;
    update_played();
    for (int i = 0; i < MAX_CLIENTS; i++) fill(&clients[i]);
    commit();
    bool waiting = false;
    for (int i = 0; i < MAX_CLIENTS; i++) {
        struct client *c = &clients[i];
        fill(c);
        if (c->drain.active && !c->pend.active && !c->count && played >= c->last_out) {
            answer(&c->drain.req, 0);
            c->drain.active = false;
        }
        waiting |= c->pend.active || c->drain.active;
    }
    if (running && waiting && uptime_ms() - last_progress > 2000) {
        printf("ses: denetleyici çalmıyor (konum ilerlemiyor)\n");
        for (int i = 0; i < MAX_CLIENTS; i++) if (clients[i].open) close_stream(&clients[i], -E_IO, false);
        stream_stop();
    }
    if (running && !open_streams() && played >= stop_at) stream_stop();
}

static int main_port;
static bool ticking;

static void update_timer(void) {
    bool want = running || recording;
    if (want == ticking) return;
    timer_set(main_port, want ? 10 : 0, want ? 10 : 0);
    ticking = want;
}

static void handle(struct ipc_msg *m) {
    long r = 0;
    bool reply = true;
    struct ipc_msg resp;
    msg_init(&resp, m->type);
    struct client *c = find_client(m->sender);
    switch (m->type) {
    case SND_INFO:
        msg_set_text(&resp, card_name);
        resp.arg[1] = volume;
        resp.arg[2] = open_streams();
        resp.arg[3] = adc >= 0 && has_in_stream;
        break;
    case SND_ATTACH:
        r = attach(m->sender, m->cap);
        m->cap = IPC_NO_HANDLE;
        break;
    case SND_OPEN:
        if (!c) { r = -E_BADF; break; }
        r = open_stream(c, (uint32_t)m->arg[0], (uint32_t)m->arg[1], (uint32_t)m->arg[2]);
        break;
    case SND_WRITE: {
        uint32_t len = (uint32_t)m->arg[0];
        if (!c || !c->open) { r = -E_BADF; break; }
        if (len > c->size || len > SND_BUF_SIZE) { r = -E_INVAL; break; }
        if (c->pend.active) { r = -E_BUSY; break; }
        c->pend.active = true; c->pend.req = *m; c->pend.len = len; c->pend.done = 0;
        reply = false;
        pump();
        break;
    }
    case SND_DRAIN:
        if (!c || !c->open) { r = 0; break; }
        if (c->drain.active) { r = -E_BUSY; break; }
        c->drain.active = true; c->drain.req = *m;
        reply = false;
        pump();
        break;
    case SND_CLOSE:
        if (c && c->open) close_stream(c, -E_PIPE, false);
        if (c) rec_stop(c, false);
        break;
    case SND_REC_OPEN:
        if (!c) { r = -E_BADF; break; }
        r = rec_open(c, (uint32_t)m->arg[0], (uint32_t)m->arg[1], (uint32_t)m->arg[2]);
        break;
    case SND_READ: {
        uint32_t len = (uint32_t)m->arg[0];
        if (!c || rec_client != c) { r = -E_BADF; break; }
        if (len < rec_fsize || len > c->size || len > SND_BUF_SIZE) { r = -E_INVAL; break; }
        if (c->rpend.active) { r = -E_BUSY; break; }
        c->rpend.active = true; c->rpend.req = *m; c->rpend.len = len;
        reply = false;
        rec_deliver();
        break;
    }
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
    if (adc >= 0 && has_in_stream) printf("ses: %s, çıkış: %s, giriş: %s\n", card_name, outputs, inputs);
    else printf("ses: %s, çıkış: %s\n", card_name, outputs);
    if (name_register("ses", main_port) < 0) { printf("ses: isim kaydı başarısız\n"); return 1; }

    for (;;) {
        update_timer();
        struct ipc_msg m;
        if (port_recv(main_port, &m) < 0) continue;
        if (m.type == IPC_TYPE_TIMER) {
            for (int i = 0; i < MAX_CLIENTS; i++)    /* calan program kapandi mi (orn. Ctrl+C) */
                if (clients[i].pid && !proc_alive((long)clients[i].pid)) forget_client(&clients[i]);
            pump();
            continue;
        }
        if (m.type == IPC_TYPE_IRQ) continue;
        handle(&m);
    }
}

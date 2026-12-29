/* kaydet - mikrofondan (ya da hat girisinden) WAV dosyasina ses kaydeder.
 *
 *   kaydet dosya.wav              5 saniye kaydeder
 *   kaydet dosya.wav 10           10 saniye
 *   kaydet -h 16000 dosya.wav 3   16000 Hz (varsayilan 48000), 1 kanal, 16 bit
 *
 * Ses surucusu ("ses") ile paylasilan bir tampon uzerinden konusur (pyos/sound.h).
 * Ayni anda tek program kayit yapabilir; calma ile birlikte calisir. */
#include <pyos.h>
#include <pyos/sound.h>

static int      snd = -1;
static uint8_t *buf;

static long call(uint32_t type, int64_t a0, int64_t a1, int64_t a2) {
    struct ipc_msg m, r;
    msg_init(&m, type);
    m.arg[0] = a0; m.arg[1] = a1; m.arg[2] = a2;
    int err = ipc_call(snd, &m, &r);
    return err < 0 ? err : r.arg[0];
}

static int connect(void) {
    snd = name_lookup("ses");
    if (snd < 0) { printf("kaydet: ses kartı yok (ses sürücüsü çalışmıyor)\n"); return -1; }
    int h = mem_create(SND_BUF_SIZE, 0);
    if (h < 0) return -1;
    buf = mem_map(h);
    if ((long)buf < 0) return -1;
    struct ipc_msg m, r;
    msg_init(&m, SND_ATTACH);
    m.cap = h;
    int err = ipc_call(snd, &m, &r);
    if (err < 0 || r.arg[0] < 0) {
        printf("kaydet: ses sürücüsüne bağlanılamadı\n");
        return -1;
    }
    return 0;
}

static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

/* 1 kanal 16 bit PCM WAV basligi; bytes: ses verisinin boyu */
static bool write_header(int fd, uint32_t rate, uint32_t bytes) {
    uint8_t h[44];
    memcpy(h, "RIFF", 4); put32(h + 4, bytes + 36);
    memcpy(h + 8, "WAVEfmt ", 8); put32(h + 16, 16);
    put16(h + 20, 1); put16(h + 22, 1);                 /* PCM, 1 kanal */
    put32(h + 24, rate); put32(h + 28, rate * 2);
    put16(h + 32, 2); put16(h + 34, 16);
    memcpy(h + 36, "data", 4); put32(h + 40, bytes);
    return write(fd, h, sizeof h) == (long)sizeof h;
}

int main(int argc, char **argv) {
    const char *path = NULL;
    int rate = 48000, seconds = 5;
    bool have_seconds = false, bad = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 && i + 1 < argc) rate = atoi(argv[++i]);
        else if (argv[i][0] == '-') bad = true;
        else if (!path) path = argv[i];
        else if (!have_seconds) { seconds = atoi(argv[i]); have_seconds = true; }
        else bad = true;
    }
    if (bad || !path || seconds <= 0 || seconds > 3600) {
        printf("Kullanım: kaydet [-h hız] <dosya.wav> [saniye]\n");
        return 1;
    }
    if (connect() < 0) return 1;
    long r = call(SND_REC_OPEN, rate, 1, 16);
    if (r < 0) {
        if (r == -E_NOENT) printf("kaydet: ses kartında mikrofon / hat girişi yok\n");
        else if (r == -E_BUSY) printf("kaydet: başka bir program kayıt yapıyor\n");
        else if (r == -E_INVAL) printf("kaydet: desteklenmeyen hız: %d Hz\n", rate);
        else printf("kaydet: kayıt başlatılamadı: %s\n", strerror((int)-r));
        return 1;
    }
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) { printf("kaydet: %s: %s\n", path, strerror(errno)); call(SND_CLOSE, 0, 0, 0); return 1; }

    uint32_t total = (uint32_t)rate * 2 * (uint32_t)seconds, done = 0;
    /* Baslik beklenen boyla yazilir: Ctrl+C ile kesilirse dosya yine calinabilir */
    bool ok = write_header(fd, (uint32_t)rate, total);
    int peak = 0;
    printf("%d saniye kaydediliyor (%d Hz)...\n", seconds, rate);
    uint32_t chunk = (uint32_t)rate / 5 * 2;            /* 0.2 saniyelik parcalar */
    if (chunk > SND_BUF_SIZE / 2) chunk = SND_BUF_SIZE / 2;
    while (ok && done < total) {
        uint32_t want = total - done < chunk ? total - done : chunk;
        long k = call(SND_READ, want, 0, 0);
        if (k <= 0) { printf("kaydet: kayıt hatası: %s\n", k ? strerror((int)-k) : "veri yok"); ok = false; break; }
        const int16_t *s = (const int16_t *)buf;
        for (long i = 0; i < k / 2; i++) {
            int v = s[i] < 0 ? -s[i] : s[i];
            if (v > peak) peak = v;
        }
        if (write(fd, buf, (size_t)k) != k) { printf("kaydet: yazılamadı: %s\n", strerror(errno)); ok = false; break; }
        done += (uint32_t)k;
    }
    call(SND_CLOSE, 0, 0, 0);
    if (done != total && lseek(fd, 0, SEEK_SET) == 0) write_header(fd, (uint32_t)rate, done);
    close(fd);
    if (!ok) return 1;
    printf("%s yazıldı: %u KiB, en yüksek düzey %%%d\n", path, (done + 44) / 1024, peak * 100 / 32767);
    return 0;
}

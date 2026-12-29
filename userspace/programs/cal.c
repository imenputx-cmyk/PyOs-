/* cal - ses calar ("çal").
 *
 *   cal dosya.wav        WAV dosyasini calar (PCM, 8/16 bit, 1/2 kanal)
 *   cal -ton 440 [ms]    verilen frekansta bir sinus sesi calar (varsayilan 1000 ms)
 *   cal -ses [0-100]     ses duzeyini gosterir / degistirir
 *
 * Ses surucusu ("ses") ile paylasilan bir tampon uzerinden konusur (pyos/sound.h).
 * Birkac cal ayni anda calisabilir (cal a.wav &): surucu sesleri karistirir.
 * Ctrl+C ile durdurulunca surucu bunu kendisi fark edip sesi keser. */
#include <pyos.h>
#include <pyos/sound.h>

static int      snd = -1;
static uint8_t *buf;

static long call(uint32_t type, int64_t a0, int64_t a1, int64_t a2, struct ipc_msg *out) {
    struct ipc_msg m, r;
    msg_init(&m, type);
    m.arg[0] = a0; m.arg[1] = a1; m.arg[2] = a2;
    int err = ipc_call(snd, &m, &r);
    if (err < 0) return err;
    if (out) *out = r;
    return r.arg[0];
}

static int connect(void) {
    snd = name_lookup("ses");
    if (snd < 0) { printf("cal: ses kartı yok (ses sürücüsü çalışmıyor)\n"); return -1; }
    return 0;
}

static int attach(void) {                       /* ornekleri gonderecegimiz paylasilan tampon */
    int h = mem_create(SND_BUF_SIZE, 0);
    if (h < 0) return -1;
    buf = mem_map(h);
    if ((long)buf < 0) return -1;
    struct ipc_msg m, r;
    msg_init(&m, SND_ATTACH);
    m.cap = h;
    int err = ipc_call(snd, &m, &r);
    if (err < 0 || r.arg[0] < 0) {
        if (err >= 0 && r.arg[0] == -E_BUSY) printf("cal: aynı anda en fazla 4 program ses çalabilir\n");
        else printf("cal: ses sürücüsüne bağlanılamadı\n");
        return -1;
    }
    return 0;
}

static int open_stream(uint32_t rate, int ch, int bits) {
    long r = call(SND_OPEN, rate, ch, bits, NULL);
    if (r == -E_INVAL) { printf("cal: desteklenmeyen biçim: %u Hz, %d kanal, %d bit\n", rate, ch, bits); return -1; }
    if (r < 0) { printf("cal: ses açılamadı: %s\n", strerror((int)-r)); return -1; }
    return 0;
}

static int play(uint32_t n) {                   /* tamponun ilk n baytini gonder */
    long r = call(SND_WRITE, n, 0, 0, NULL);
    if (r < 0) { printf("cal: çalma hatası: %s\n", strerror((int)-r)); return -1; }
    return 0;
}

static void finish(void) {
    call(SND_DRAIN, 0, 0, 0, NULL);
    call(SND_CLOSE, 0, 0, 0, NULL);
}

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

static int play_wav(const char *path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) { printf("cal: %s: %s\n", path, strerror(errno)); return 1; }
    uint8_t h[12];
    if (read(fd, h, 12) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) {
        printf("cal: %s: WAV dosyası değil\n", path); close(fd); return 1;
    }
    uint16_t format = 0, ch = 0, bits = 0;
    uint32_t rate = 0, data_len = 0;
    for (;;) {                                   /* parcalar: "fmt " ve "data" lazim */
        uint8_t c[8];
        if (read(fd, c, 8) != 8) { printf("cal: %s: ses verisi bulunamadı\n", path); close(fd); return 1; }
        uint32_t size = le32(c + 4);
        if (!memcmp(c, "fmt ", 4)) {
            uint8_t f[16];
            if (size < 16 || read(fd, f, 16) != 16) { printf("cal: bozuk WAV\n"); close(fd); return 1; }
            format = le16(f); ch = le16(f + 2); rate = le32(f + 4); bits = le16(f + 14);
            if (size > 16) lseek(fd, (long)(size - 16 + (size & 1)), SEEK_CUR);
        } else if (!memcmp(c, "data", 4)) {
            data_len = size;
            break;
        } else lseek(fd, (long)(size + (size & 1)), SEEK_CUR);
    }
    if (format != 1 && format != 0xFFFE) { printf("cal: sadece sıkıştırılmamış (PCM) WAV çalınabilir\n"); close(fd); return 1; }
    uint32_t frame = (uint32_t)ch * bits / 8;
    if (!frame) { printf("cal: bozuk WAV\n"); close(fd); return 1; }
    uint32_t ms = (uint32_t)((uint64_t)data_len / frame * 1000 / (rate ? rate : 1));
    printf("çalınıyor: %s (%u Hz, %s, %u bit, %u.%u sn)\n", path, rate, ch == 1 ? "mono" : "stereo", bits,
           ms / 1000, ms % 1000 / 100);
    if (open_stream(rate, ch, bits) < 0) { close(fd); return 1; }

    uint32_t chunk = SND_BUF_SIZE / 2 / frame * frame;
    uint32_t left = data_len;
    long start = uptime_ms();
    while (left > 0) {
        uint32_t want = left < chunk ? left : chunk;
        long n = read(fd, buf, want);
        if (n <= 0) break;
        n -= n % frame;
        if (n == 0) break;
        if (play((uint32_t)n) < 0) { close(fd); return 1; }
        left -= (uint32_t)n;
    }
    finish();
    close(fd);
    long took = uptime_ms() - start;
    printf("bitti (%ld.%ld sn)\n", took / 1000, took % 1000 / 100);
    return 0;
}

/* Basit sinus: aciyi [-pi, pi] araligina getirip Taylor serisi */
static double sine(double x) {
    const double pi = 3.14159265358979323846;
    while (x > pi) x -= 2 * pi;
    while (x < -pi) x += 2 * pi;
    double x2 = x * x, term = x, sum = x;
    for (int k = 1; k < 10; k++) { term *= -x2 / ((2 * k) * (2 * k + 1)); sum += term; }
    return sum;
}

static int play_tone(int hz, int ms) {
    const uint32_t rate = 48000;
    if (hz < 20 || hz > 20000 || ms <= 0) { printf("cal: frekans 20-20000 Hz, süre 0'dan büyük olmalı\n"); return 1; }
    printf("ton: %d Hz, %d ms\n", hz, ms);
    if (open_stream(rate, 1, 16) < 0) return 1;
    uint32_t total = rate * (uint32_t)ms / 1000, done = 0;
    double phase = 0, step = 2 * 3.14159265358979323846 * hz / rate;
    int16_t *s = (int16_t *)buf;
    while (done < total) {
        uint32_t n = total - done < 8192 ? total - done : 8192;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t k = done + i;
            double env = 1.0;                    /* tikirti olmasin: 5 ms acilma / kapanma */
            if (k < rate / 200) env = (double)k / (rate / 200);
            if (total - k < rate / 200) env = (double)(total - k) / (rate / 200);
            s[i] = (int16_t)(12000 * env * sine(phase));
            phase += step;
            if (phase > 6.283185307179586) phase -= 6.283185307179586;
        }
        if (play(n * 2) < 0) return 1;
        done += n;
    }
    finish();
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        printf("kullanım: cal <dosya.wav>\n"
               "          cal -ton <frekans Hz> [süre ms]\n"
               "          cal -ses [0-100]\n");
        return 1;
    }
    if (connect() < 0) return 1;
    if (!strcmp(argv[1], "-ses")) {
        struct ipc_msg r;
        long v = call(SND_VOLUME, argc > 2 ? atoi(argv[2]) : -1, 0, 0, NULL);
        if (v < 0) { printf("cal: %s\n", strerror((int)-v)); return 1; }
        call(SND_INFO, 0, 0, 0, &r);
        r.data[r.length < IPC_DATA_MAX ? r.length : IPC_DATA_MAX - 1] = 0;
        printf("%s\nses düzeyi: %ld, çalan: %ld\n", (char *)r.data, v, (long)r.arg[2]);
        return 0;
    }
    if (!strcmp(argv[1], "-ton")) {
        if (argc < 3) { printf("kullanım: cal -ton <frekans Hz> [süre ms]\n"); return 1; }
        if (attach() < 0) return 1;
        return play_tone(atoi(argv[2]), argc > 3 ? atoi(argv[3]) : 1000);
    }
    if (attach() < 0) return 1;
    return play_wav(argv[1]);
}

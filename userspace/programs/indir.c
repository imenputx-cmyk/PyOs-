/* indir - Internetten dosya indirir (HTTP), Unix'teki wget gibi.
 *
 *   indir http://10.0.2.2:8000/dosya.txt          -> dosya.txt
 *   indir http://ornek.com/ sayfa.html            -> sayfa.html
 *   indir -                                       (cikisa yazar: indir http://... -)
 *
 * HTTP/1.0 kullanir: sunucu veriyi gonderip baglantiyi kapatir. Yonlendirmeleri
 * (301, 302...) izler. HTTPS (sifreli) desteklenmez. */
#include <pyos.h>

#define MAX_REDIRECTS 5

struct url { char host[128]; int port; char path[512]; };

static int parse_url(const char *s, struct url *u) {
    if (strncmp(s, "http://", 7) == 0) s += 7;
    else if (strncmp(s, "https://", 8) == 0) { printf("indir: HTTPS desteklenmiyor (sadece http://)\n"); return -1; }
    size_t i = 0;
    while (*s && *s != '/' && *s != ':' && i < sizeof u->host - 1) u->host[i++] = *s++;
    u->host[i] = '\0';
    u->port = 80;
    if (*s == ':') { s++; u->port = 0; while (*s >= '0' && *s <= '9') u->port = u->port * 10 + (*s++ - '0'); }
    if (*s && *s != '/') return -1;
    strncpy_safe(u->path, *s ? s : "/", sizeof u->path);
    return u->host[0] && u->port > 0 && u->port < 65536 ? 0 : -1;
}

/* Dosya adi: yolun son parcasi (bossa index.html) */
static void default_name(const struct url *u, char *out, size_t n) {
    const char *p = strrchr(u->path, '/');
    p = p ? p + 1 : u->path;
    size_t len = 0;
    while (p[len] && p[len] != '?' && p[len] != '#') len++;
    if (!len) { strncpy_safe(out, "index.html", n); return; }
    if (len >= n) len = n - 1;
    memcpy(out, p, len); out[len] = '\0';
}

static bool header_value(const char *headers, const char *name, char *out, size_t n) {
    size_t nl = strlen(name);
    for (const char *p = headers; *p; ) {
        const char *end = strchr(p, '\n');
        if (!end) end = p + strlen(p);
        bool match = (size_t)(end - p) > nl && p[nl] == ':';
        for (size_t i = 0; match && i < nl; i++) {
            char a = p[i], b = name[i];
            if (a >= 'A' && a <= 'Z') a += 32;
            if (b >= 'A' && b <= 'Z') b += 32;
            if (a != b) match = false;
        }
        if (match) {
            const char *v = p + nl + 1;
            while (*v == ' ') v++;
            size_t len = (size_t)(end - v);
            while (len && (v[len - 1] == '\r' || v[len - 1] == ' ')) len--;
            if (len >= n) len = n - 1;
            memcpy(out, v, len); out[len] = '\0';
            return true;
        }
        p = *end ? end + 1 : end;
    }
    return false;
}

static char buf[32 * 1024];
static char head[8192];

int main(int argc, char **argv) {
    if (argc < 2) { printf("Kullanım: indir <http://adres/yol> [dosya | -]\n"); return 1; }
    struct url u;
    if (parse_url(argv[1], &u) < 0) { printf("indir: geçersiz adres: %s\n", argv[1]); return 1; }
    const char *out_name = argc > 2 ? argv[2] : NULL;

    for (int redirect = 0; ; redirect++) {
        uint32_t ip;
        int err = net_resolve(u.host, &ip);
        if (err < 0) { printf("indir: %s bulunamadı: %s\n", u.host, strerror(-err)); return 1; }
        int s = net_socket(NET_TCP);
        if (s < 0) { printf("indir: soket açılamadı: %s\n", strerror(-s)); return 1; }
        char ipstr[16];
        bool to_stdout = out_name && strcmp(out_name, "-") == 0;
        if (!to_stdout) printf("%s (%s:%d) bağlanılıyor... ", u.host, net_ip_str(ip, ipstr), u.port);
        if ((err = net_connect(s, ip, u.port)) < 0) { printf("olmadı: %s\n", strerror(-err)); net_close(s); return 1; }

        int n = snprintf(buf, sizeof buf, "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: PyOs-indir/1.0\r\n"
                         "Accept: */*\r\nConnection: close\r\n\r\n", u.path, u.host);
        if (net_send(s, buf, (size_t)n) != n) { printf("istek gönderilemedi\n"); net_close(s); return 1; }

        /* Basliklari oku: bos satira kadar */
        size_t hl = 0;
        char *body = NULL;
        while (!body) {
            if (hl >= sizeof head - 1) { printf("başlıklar çok uzun\n"); net_close(s); return 1; }
            long k = net_recv(s, head + hl, sizeof head - 1 - hl, 15000);
            if (k <= 0) { printf("sunucu cevap vermedi%s\n", k < 0 ? " (süre doldu)" : ""); net_close(s); return 1; }
            hl += (size_t)k;
            head[hl] = '\0';
            for (size_t i = 0; i + 3 < hl; i++)
                if (head[i] == '\r' && head[i + 1] == '\n' && head[i + 2] == '\r' && head[i + 3] == '\n') { body = head + i + 4; head[i + 2] = '\0'; break; }
        }
        size_t body_have = hl - (size_t)(body - head);
        int status = 0;
        const char *sp = strchr(head, ' ');
        if (sp) status = atoi(sp + 1);
        if (!to_stdout) printf("%d\n", status);

        char loc[600];
        if (status >= 300 && status < 400 && header_value(head, "Location", loc, sizeof loc)) {
            net_close(s);
            if (redirect >= MAX_REDIRECTS) { printf("indir: çok fazla yönlendirme\n"); return 1; }
            if (loc[0] == '/') strncpy_safe(u.path, loc, sizeof u.path);
            else if (parse_url(loc, &u) < 0) { printf("indir: yönlendirme anlaşılamadı: %s\n", loc); return 1; }
            printf("  -> %s\n", loc);
            continue;
        }
        if (status != 200) { printf("indir: sunucu hata verdi: %s\n", head); net_close(s); return 1; }

        char lenstr[32];
        long total = header_value(head, "Content-Length", lenstr, sizeof lenstr) ? atoi(lenstr) : -1;
        char name[128];
        if (out_name) strncpy_safe(name, out_name, sizeof name);
        else default_name(&u, name, sizeof name);
        int fd = to_stdout ? 1 : open(name, O_WRONLY | O_CREAT | O_TRUNC);
        if (fd < 0) { printf("indir: %s açılamadı: %s\n", name, strerror(errno)); net_close(s); return 1; }

        long got = 0, start = uptime_ms(), last_print = 0;
        if (body_have) { write(fd, body, body_have); got += (long)body_have; }
        for (bool done = false; !done; ) {
            /* Ag kucuk parcalar verir (~1,5 KiB); diske buyuk bloklarla yazmak cok daha hizli */
            size_t fill = 0;
            while (fill < sizeof buf - 2048) {
                long k = net_recv(s, buf + fill, sizeof buf - fill, 30000);
                if (k < 0) { printf("\nindir: bağlantı hatası: %s\n", strerror((int)-k)); done = true; break; }
                if (k == 0) { done = true; break; }
                fill += (size_t)k;
            }
            if (fill && write(fd, buf, fill) != (long)fill) { printf("\nindir: yazılamadı: %s\n", strerror(errno)); break; }
            got += (long)fill;
            if (!to_stdout && uptime_ms() - last_print > 500) {
                last_print = uptime_ms();
                if (total > 0) printf("\r  %ld / %ld KiB (%%%ld)", got / 1024, total / 1024, got * 100 / total);
                else printf("\r  %ld KiB", got / 1024);
            }
        }
        net_close(s);
        if (!to_stdout) close(fd);
        long ms = uptime_ms() - start;
        if (ms < 1) ms = 1;
        if (!to_stdout)
            printf("\r%s kaydedildi: %ld bayt, %ld ms (%ld KiB/sn)\n", name, got, ms, got * 1000 / 1024 / ms);
        return total < 0 || got == total ? 0 : 1;
    }
}

/* indir - Internetten dosya indirir (HTTP ve HTTPS), Unix'teki wget gibi.
 *
 *   indir http://10.0.2.2:8000/dosya.txt          -> dosya.txt
 *   indir https://ornek.com/ sayfa.html           -> sayfa.html
 *   indir http://... -                            (cikisa yazar)
 *   indir -ca kok.pem https://...                 (bu sertifikalara guven)
 *
 * HTTP/1.0 kullanir: sunucu veriyi gonderip baglantiyi kapatir. Yonlendirmeleri
 * (301, 302...) izler.
 *
 * HTTPS: baglanti TLS ile sifrelenir (BearSSL kutuphanesi, third_party/bearssl).
 * Sunucunun sertifikasi, guvenilen kok sertifikalardan (varsayilan:
 * /sistem/sertifikalar.pem) birine zincirle baglanmali, suresi dolmamis olmali ve
 * adresteki ada ait olmali. Biri tutmazsa indir baglantiyi keser. */
#include <pyos.h>
#include <bearssl.h>

#define MAX_REDIRECTS 5
#define DEFAULT_CA    "/sistem/sertifikalar.pem"

struct url { char host[128]; int port; char path[512]; bool tls; };

static int parse_url(const char *s, struct url *u) {
    if (strncmp(s, "http://", 7) == 0) { s += 7; u->tls = false; }
    else if (strncmp(s, "https://", 8) == 0) { s += 8; u->tls = true; }
    else u->tls = false;
    size_t i = 0;
    if (*s == '[') {                             /* IPv6 adresi: http://[fec0::2]:8080/ */
        s++;
        while (*s && *s != ']' && i < sizeof u->host - 1) u->host[i++] = *s++;
        if (*s++ != ']') return -1;
    } else {
        while (*s && *s != '/' && *s != ':' && i < sizeof u->host - 1) u->host[i++] = *s++;
    }
    u->host[i] = '\0';
    u->port = u->tls ? 443 : 80;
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

/* ================= Guvenilen kok sertifikalar ================= */
static br_x509_trust_anchor *anchors;
static size_t                anchor_count;

struct bytes { uint8_t *data; size_t len, cap; };

static void bytes_add(struct bytes *b, const void *src, size_t len) {
    if (b->len + len > b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 1024;
        while (cap < b->len + len) cap *= 2;
        uint8_t *d = realloc(b->data, cap);
        if (!d) return;
        b->data = d; b->cap = cap;
    }
    memcpy(b->data + b->len, src, len);
    b->len += len;
}
static void bytes_cb(void *ctx, const void *src, size_t len) { bytes_add(ctx, src, len); }

static void *copy_of(const void *src, size_t len) {
    void *p = malloc(len ? len : 1);
    if (p) memcpy(p, src, len);
    return p;
}

/* Bir sertifikayi (DER) cozup guvenilen kok listesine ekle */
static void add_anchor(const uint8_t *der, size_t len) {
    struct bytes dn = { 0 };
    br_x509_decoder_context dc;
    br_x509_decoder_init(&dc, bytes_cb, &dn);
    br_x509_decoder_push(&dc, der, len);
    const br_x509_pkey *pk = br_x509_decoder_get_pkey(&dc);
    if (!pk || br_x509_decoder_last_error(&dc)) { free(dn.data); return; }
    br_x509_trust_anchor *t = realloc(anchors, (anchor_count + 1) * sizeof *t);
    if (!t) { free(dn.data); return; }
    anchors = t;
    t = &anchors[anchor_count];
    t->dn.data = dn.data;
    t->dn.len = dn.len;
    t->flags = br_x509_decoder_isCA(&dc) ? BR_X509_TA_CA : 0;
    t->pkey.key_type = pk->key_type;
    if (pk->key_type == BR_KEYTYPE_RSA) {
        t->pkey.key.rsa.n = copy_of(pk->key.rsa.n, pk->key.rsa.nlen);
        t->pkey.key.rsa.nlen = pk->key.rsa.nlen;
        t->pkey.key.rsa.e = copy_of(pk->key.rsa.e, pk->key.rsa.elen);
        t->pkey.key.rsa.elen = pk->key.rsa.elen;
    } else if (pk->key_type == BR_KEYTYPE_EC) {
        t->pkey.key.ec.curve = pk->key.ec.curve;
        t->pkey.key.ec.q = copy_of(pk->key.ec.q, pk->key.ec.qlen);
        t->pkey.key.ec.qlen = pk->key.ec.qlen;
    } else { free(dn.data); return; }
    anchor_count++;
}

/* PEM dosyasindaki butun "CERTIFICATE" bloklarini yukle */
static int load_anchors(const char *path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -errno;
    br_pem_decoder_context pc;
    br_pem_decoder_init(&pc);
    struct bytes der = { 0 };
    bool in_cert = false;
    static char chunk[4096];
    long n;
    while ((n = read(fd, chunk, sizeof chunk)) > 0) {
        size_t off = 0;
        while (off < (size_t)n) {
            off += br_pem_decoder_push(&pc, chunk + off, (size_t)n - off);
            switch (br_pem_decoder_event(&pc)) {
            case BR_PEM_BEGIN_OBJ: {
                const char *name = br_pem_decoder_name(&pc);
                in_cert = !strcmp(name, "CERTIFICATE") || !strcmp(name, "X509 CERTIFICATE");
                der.len = 0;
                br_pem_decoder_setdest(&pc, in_cert ? bytes_cb : NULL, &der);
                break;
            }
            case BR_PEM_END_OBJ:
                if (in_cert && der.len) add_anchor(der.data, der.len);
                in_cert = false;
                break;
            case BR_PEM_ERROR:
                close(fd); free(der.data);
                return -E_INVAL;
            }
        }
    }
    close(fd);
    free(der.data);
    return (int)anchor_count;
}

/* ================= Baglanti: duz TCP ya da TLS ================= */
static int  sock = -1;
static bool use_tls;
static br_ssl_client_context    sc;
static br_x509_minimal_context  xc;
static br_sslio_context         ioc;
static unsigned char            tls_buf[BR_SSL_BUFSIZE_BIDI];

static int sock_read(void *ctx, unsigned char *buf, size_t len) {
    (void)ctx;
    long k = net_recv(sock, buf, len, 30000);
    return k > 0 ? (int)k : -1;
}
static int sock_write(void *ctx, const unsigned char *buf, size_t len) {
    (void)ctx;
    long k = net_send(sock, buf, len);
    return k > 0 ? (int)k : -1;
}

static const char *tls_error(int err) {
    switch (err) {
    case BR_ERR_X509_NOT_TRUSTED:     return "sertifika güvenilir bir köke bağlanmıyor";
    case BR_ERR_X509_BAD_SERVER_NAME: return "sertifika bu adrese ait değil";
    case BR_ERR_X509_EXPIRED:         return "sertifikanın süresi dolmuş ya da henüz geçerli değil (saat doğru mu?)";
    case BR_ERR_X509_TIME_UNKNOWN:    return "saat bilinmiyor";
    case BR_ERR_NO_RANDOM:            return "rastgelelik kaynağı yok";
    case BR_ERR_BAD_VERSION:
    case BR_ERR_BAD_CIPHER_SUITE:     return "sunucuyla ortak bir şifreleme yöntemi yok";
    case BR_ERR_IO:                   return "bağlantı koptu";
    }
    if (err >= BR_ERR_RECV_FATAL_ALERT) return "sunucu bağlantıyı reddetti (uyarı)";
    if (err >= 32 && err < 64)        return "sertifika hatası";
    return "TLS hatası";
}

/* ================= IP adresiyle baglanirken sertifika denetimi =================
 * BearSSL sertifikadaki adi (DNS) denetler ama IP adresini denetlemez. IP ile
 * baglanirken BearSSL'in denetleyicisini sariyoruz: zincir ayni sekilde denetlenir
 * (ad denetimi kapali), ayrica sunucunun kendi sertifikasi kopyalanir ve "Konu Diger
 * Adi" (subjectAltName) uzantisinda bu IP adresinin yazip yazmadigina bakilir. */
struct der { const uint8_t *p; size_t n; };

/* Siradaki ogeyi (etiket, uzunluk, icerik) oku */
static bool der_next(struct der *d, uint8_t *tag, struct der *content) {
    if (d->n < 2) return false;
    *tag = d->p[0];
    size_t len = d->p[1], hl = 2;
    if (len & 0x80) {
        size_t k = len & 0x7F;
        if (k == 0 || k > 3 || d->n < 2 + k) return false;
        len = 0;
        for (size_t i = 0; i < k; i++) len = len << 8 | d->p[2 + i];
        hl += k;
    }
    if (d->n - hl < len) return false;
    content->p = d->p + hl; content->n = len;
    d->p += hl + len; d->n -= hl + len;
    return true;
}

static bool cert_has_ip(const uint8_t *cert, size_t len, const struct net_addr *ip) {
    static const uint8_t san_oid[] = { 0x55, 0x1D, 0x11 };   /* 2.5.29.17 */
    uint8_t v4[4] = { (uint8_t)(ip->ip >> 24), (uint8_t)(ip->ip >> 16), (uint8_t)(ip->ip >> 8), (uint8_t)ip->ip };
    const uint8_t *want = ip->v6 ? ip->ip6 : v4;     /* sertifikada IPv4 4, IPv6 16 bayt */
    size_t wn = ip->v6 ? 16 : 4;
    struct der d = { cert, len }, c, tbs, e;
    uint8_t tag;
    if (!der_next(&d, &tag, &c) || tag != 0x30) return false;          /* Certificate */
    if (!der_next(&c, &tag, &tbs) || tag != 0x30) return false;        /* tbsCertificate */
    while (der_next(&tbs, &tag, &e)) {
        if (tag != 0xA3) continue;                                     /* [3] uzantilar */
        struct der exts;
        if (!der_next(&e, &tag, &exts) || tag != 0x30) return false;
        struct der ext;
        while (der_next(&exts, &tag, &ext)) {
            struct der oid, val;
            if (tag != 0x30 || !der_next(&ext, &tag, &oid) || tag != 0x06) continue;
            if (oid.n != 3 || memcmp(oid.p, san_oid, 3)) continue;
            if (!der_next(&ext, &tag, &val)) return false;
            if (tag == 0x01 && !der_next(&ext, &tag, &val)) return false;   /* "kritik" bayragi */
            if (tag != 0x04) return false;
            struct der names, gn;
            if (!der_next(&val, &tag, &names) || tag != 0x30) return false;
            while (der_next(&names, &tag, &gn))
                if (tag == 0x87 && gn.n == wn && !memcmp(gn.p, want, wn)) return true;   /* iPAddress */
            return false;
        }
    }
    return false;
}

struct ip_check {
    const br_x509_class *vtable;
    const br_x509_class **inner;
    struct net_addr ip;
    int      index;                              /* zincirdeki kacinci sertifika */
    uint8_t  leaf[8192];
    size_t   leaf_len;
    bool     too_big;
};
static struct ip_check ipc;

static void ipc_start_chain(const br_x509_class **ctx, const char *name) {
    struct ip_check *x = (struct ip_check *)ctx;
    (void)name;
    x->index = -1; x->leaf_len = 0; x->too_big = false;
    (*x->inner)->start_chain(x->inner, NULL);    /* ad denetimi yok: IP'yi biz denetleriz */
}
static void ipc_start_cert(const br_x509_class **ctx, uint32_t length) {
    struct ip_check *x = (struct ip_check *)ctx;
    x->index++;
    (*x->inner)->start_cert(x->inner, length);
}
static void ipc_append(const br_x509_class **ctx, const unsigned char *buf, size_t len) {
    struct ip_check *x = (struct ip_check *)ctx;
    if (x->index == 0) {
        if (x->leaf_len + len > sizeof x->leaf) x->too_big = true;
        else { memcpy(x->leaf + x->leaf_len, buf, len); x->leaf_len += len; }
    }
    (*x->inner)->append(x->inner, buf, len);
}
static void ipc_end_cert(const br_x509_class **ctx) {
    struct ip_check *x = (struct ip_check *)ctx;
    (*x->inner)->end_cert(x->inner);
}
static unsigned ipc_end_chain(const br_x509_class **ctx) {
    struct ip_check *x = (struct ip_check *)ctx;
    unsigned err = (*x->inner)->end_chain(x->inner);
    if (err) return err;                         /* zincir zaten guvenilmez */
    if (x->too_big || !cert_has_ip(x->leaf, x->leaf_len, &x->ip)) return BR_ERR_X509_BAD_SERVER_NAME;
    return 0;
}
static const br_x509_pkey *ipc_get_pkey(const br_x509_class *const *ctx, unsigned *usages) {
    const struct ip_check *x = (const struct ip_check *)ctx;
    return (*x->inner)->get_pkey(x->inner, usages);
}
static const br_x509_class ip_check_class = {
    sizeof(struct ip_check), ipc_start_chain, ipc_start_cert, ipc_append, ipc_end_cert, ipc_end_chain, ipc_get_pkey
};

static bool tls_start(const char *host) {
    /* Sunucu sertifikasinin gecerliligini olcmek icin saat: 0. yildan beri gun + saniye */
    long now = time_now();
    br_ssl_client_init_full(&sc, &xc, anchors, anchor_count);
    br_x509_minimal_set_time(&xc, (uint32_t)(now / 86400 + 719528), (uint32_t)(now % 86400));
    br_ssl_engine_set_buffer(&sc.eng, tls_buf, sizeof tls_buf, 1);
    uint8_t seed[64];                            /* cekirdegin rastgelelik havuzundan tohum */
    if (entropy(seed, sizeof seed) != sizeof seed) return false;
    br_ssl_engine_inject_entropy(&sc.eng, seed, sizeof seed);
    struct net_addr ip;
    if (net_parse_addr(host, &ip) == 0) {        /* IP adresi: sertifikada IP olarak yazmali */
        ipc.vtable = &ip_check_class;
        ipc.inner = &xc.vtable;
        ipc.ip = ip;
        br_ssl_engine_set_x509(&sc.eng, &ipc.vtable);
        host = NULL;                             /* IP adresi SNI olarak gonderilmez */
    }
    if (!br_ssl_client_reset(&sc, host, 0)) return false;
    br_sslio_init(&ioc, &sc.eng, sock_read, NULL, sock_write, NULL);
    return true;
}

static long conn_send(const void *buf, size_t len) {
    if (!use_tls) return net_send(sock, buf, len);
    if (br_sslio_write_all(&ioc, buf, len) < 0 || br_sslio_flush(&ioc) < 0) return -1;
    return (long)len;
}

/* > 0: bayt, 0: baglanti kapandi, < 0: hata */
static long conn_recv(void *buf, size_t len, int timeout) {
    if (!use_tls) return net_recv(sock, buf, len, timeout);
    int k = br_sslio_read(&ioc, buf, len);
    if (k > 0) return k;
    int err = br_ssl_engine_last_error(&sc.eng);
    return err == BR_ERR_OK ? 0 : -err - 1000;   /* -1000'den kucuk: TLS hatasi */
}

static void conn_close(void) {
    if (use_tls && br_ssl_engine_current_state(&sc.eng) != BR_SSL_CLOSED) br_sslio_close(&ioc);
    if (sock >= 0) net_close(sock);
    sock = -1;
}

static const char *recv_error(long k) {
    if (k <= -1000) return tls_error((int)(-k - 1000));
    return strerror((int)-k);
}

static char buf[32 * 1024];
static char head[8192];

int main(int argc, char **argv) {
    const char *ca_file = DEFAULT_CA;
    int a = 1;
    if (a + 1 < argc && !strcmp(argv[a], "-ca")) { ca_file = argv[a + 1]; a += 2; }
    if (a >= argc) {
        printf("Kullanım: indir [-ca kök.pem] <http(s)://adres/yol> [dosya | -]\n");
        return 1;
    }
    struct url u;
    if (parse_url(argv[a], &u) < 0) { printf("indir: geçersiz adres: %s\n", argv[a]); return 1; }
    const char *out_name = a + 1 < argc ? argv[a + 1] : NULL;
    bool to_stdout = out_name && strcmp(out_name, "-") == 0;

    for (int redirect = 0; ; redirect++) {
        use_tls = u.tls;
        if (use_tls && !anchors) {
            int n = load_anchors(ca_file);
            if (n <= 0) {
                printf("indir: güvenilen sertifikalar okunamadı (%s): %s\n", ca_file,
                       n == 0 ? "içinde sertifika yok" : strerror(-n));
                return 1;
            }
        }
        struct net_addr ip;
        int err = net_resolve_addr(u.host, &ip, 0);  /* IPv4, yoksa IPv6 */
        if (err < 0) { printf("indir: %s bulunamadı: %s\n", u.host, strerror(-err)); return 1; }
        sock = net_socket(NET_TCP);
        if (sock < 0) { printf("indir: soket açılamadı: %s\n", strerror(-sock)); return 1; }
        char ipstr[NET_ADDR_STRLEN];
        if (!to_stdout) printf(ip.v6 ? "%s ([%s]:%d) bağlanılıyor%s... " : "%s (%s:%d) bağlanılıyor%s... ",
                               u.host, net_addr_str(&ip, ipstr), u.port, use_tls ? " (şifreli)" : "");
        if ((err = net_connect_addr(sock, &ip, u.port)) < 0) { printf("olmadı: %s\n", strerror(-err)); conn_close(); return 1; }
        if (use_tls && !tls_start(u.host)) { printf("TLS başlatılamadı\n"); conn_close(); return 1; }

        char hostname[132];                      /* IPv6 adresi koseli parantezle yazilir */
        snprintf(hostname, sizeof hostname, strchr(u.host, ':') ? "[%s]" : "%s", u.host);
        int n = snprintf(buf, sizeof buf, "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: PyOs-indir/1.1\r\n"
                         "Accept: */*\r\nConnection: close\r\n\r\n", u.path, hostname);
        if (conn_send(buf, (size_t)n) != n) {   /* TLS'de el sikisma (sertifika denetimi) burada olur */
            int e = use_tls ? br_ssl_engine_last_error(&sc.eng) : 0;
            printf("%sindir: %s\n", to_stdout ? "" : "\n", e ? tls_error(e) : "istek gönderilemedi");
            conn_close();
            return 1;
        }

        /* Basliklari oku: bos satira kadar */
        size_t hl = 0;
        char *body = NULL;
        while (!body) {
            if (hl >= sizeof head - 1) { printf("başlıklar çok uzun\n"); conn_close(); return 1; }
            long k = conn_recv(head + hl, sizeof head - 1 - hl, 15000);
            if (k <= 0) {
                printf("sunucu cevap vermedi%s%s\n", k < 0 ? ": " : "", k < 0 ? recv_error(k) : "");
                conn_close();
                return 1;
            }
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
            conn_close();
            if (redirect >= MAX_REDIRECTS) { printf("indir: çok fazla yönlendirme\n"); return 1; }
            if (loc[0] == '/') strncpy_safe(u.path, loc, sizeof u.path);
            else if (parse_url(loc, &u) < 0) { printf("indir: yönlendirme anlaşılamadı: %s\n", loc); return 1; }
            printf("  -> %s\n", loc);
            continue;
        }
        if (status != 200) { printf("indir: sunucu hata verdi: %s\n", head); conn_close(); return 1; }

        char lenstr[32];
        long total = header_value(head, "Content-Length", lenstr, sizeof lenstr) ? atoi(lenstr) : -1;
        char name[128];
        if (out_name) strncpy_safe(name, out_name, sizeof name);
        else default_name(&u, name, sizeof name);
        int fd = to_stdout ? 1 : open(name, O_WRONLY | O_CREAT | O_TRUNC);
        if (fd < 0) { printf("indir: %s açılamadı: %s\n", name, strerror(errno)); conn_close(); return 1; }

        long got = 0, start = uptime_ms(), last_print = 0;
        long fail = 0;
        if (body_have) { write(fd, body, body_have); got += (long)body_have; }
        for (bool done = false; !done; ) {
            /* Ag kucuk parcalar verir (~1,5 KiB); diske buyuk bloklarla yazmak cok daha hizli */
            size_t fill = 0;
            while (fill < sizeof buf - 2048) {
                if (total >= 0 && got + (long)fill >= total) { done = true; break; }   /* hepsi geldi */
                long k = conn_recv(buf + fill, sizeof buf - fill, 30000);
                if (k < 0) { fail = k; done = true; break; }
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
        conn_close();
        if (!to_stdout) close(fd);
        /* Uzunlugu bilinmeyen sifreli indirmede bitis ancak sunucunun "kapatiyorum" (close_notify)
         * kaydiyla anlasilir; o gelmeden kopan baglanti eksik veri demektir. */
        if (fail && (total < 0 || got != total)) printf("\nindir: bağlantı hatası: %s\n", recv_error(fail));
        long ms = uptime_ms() - start;
        if (ms < 1) ms = 1;
        if (!to_stdout)
            printf("\r%s kaydedildi: %ld bayt, %ld ms (%ld KiB/sn)\n", name, got, ms, got * 1000 / 1024 / ms);
        if (total >= 0 && got != total) { printf("indir: eksik indi (%ld / %ld bayt)\n", got, total); return 1; }
        return fail && total < 0 ? 1 : 0;
    }
}

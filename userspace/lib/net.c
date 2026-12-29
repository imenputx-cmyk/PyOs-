/* net.c - Ag fonksiyonlari: "ag" sunucusuyla konusur (pyos/net.h).
 * Veri, sunucuyla paylasilan 64 KiB'lik bir tampondan gecer. */
#include <pyos.h>

static int   ag = -1;            /* ag sunucusuna tutamak */
static int   buf_h = -1;
static char *buf;

static int connect_server(void) {
    if (ag >= 0) return 0;
    int h = name_lookup("ag");
    if (h < 0) return h == -E_NOENT ? -E_NETUNREACH : h;
    if (buf_h < 0) {
        buf_h = mem_create(NET_BUF_SIZE, 0);
        if (buf_h < 0) { handle_close(h); return buf_h; }
        buf = mem_map(buf_h);
        if ((long)buf < 0) { handle_close(h); buf = NULL; return -E_NOMEM; }
    }
    struct ipc_msg m, r;
    msg_init(&m, NET_ATTACH);
    m.cap = buf_h;                       /* tutamagin kopyasi gider, bizimki kalir */
    int err = ipc_call(h, &m, &r);
    if (!err) err = (int)r.arg[0];
    if (err < 0) { handle_close(h); return err; }
    ag = h;
    return 0;
}

/* Istek gonder, cevabi al. Sonuc r->arg[0] (ya da IPC hatasi). */
static long call(uint32_t type, int64_t a0, int64_t a1, int64_t a2, int64_t a3, struct ipc_msg *r) {
    int err = connect_server();
    if (err < 0) return err;
    struct ipc_msg m;
    msg_init(&m, type);
    m.arg[0] = a0; m.arg[1] = a1; m.arg[2] = a2; m.arg[3] = a3;
    err = ipc_call(ag, &m, r);
    if (err < 0) { handle_close(ag); ag = -1; return err == -E_PIPE ? -E_NETUNREACH : err; }
    return r->arg[0];
}

int net_info(struct net_info *out) {
    struct ipc_msg r;
    memset(out, 0, sizeof *out);
    long e = call(NET_INFO, 0, 0, 0, 0, &r);
    if (e < 0) return (int)e;
    memcpy(out, r.data, r.length < sizeof *out ? r.length : sizeof *out);
    return 0;
}

char *net_ip_str(uint32_t ip, char *out) {
    snprintf(out, 16, "%u.%u.%u.%u", ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255);
    return out;
}

int net_parse_ip(const char *s, uint32_t *ip) {
    uint32_t v = 0;
    for (int part = 0; part < 4; part++) {
        if (*s < '0' || *s > '9') return -E_INVAL;
        uint32_t n = 0;
        while (*s >= '0' && *s <= '9') { n = n * 10 + (uint32_t)(*s++ - '0'); if (n > 255) return -E_INVAL; }
        v = v << 8 | n;
        if (part < 3 && *s++ != '.') return -E_INVAL;
    }
    if (*s) return -E_INVAL;
    *ip = v;
    return 0;
}

/* /sistem/hosts: elle verilen adlar (Unix'teki /etc/hosts gibi). Her satir:
 *   10.0.2.2   deneme.pyos  diger-ad      (# ile baslayan satirlar aciklama)
 *   fec0::2    deneme6.pyos               (IPv6 de olur)
 * want: 4 sadece IPv4, 6 sadece IPv6, 0 hangisi once gelirse */
static bool hosts_lookup(const char *host, struct net_addr *out, int want) {
    int fd = open("/sistem/hosts", O_RDONLY);
    if (fd < 0) return false;
    static char text[4096];
    long n = read(fd, text, sizeof text - 1);
    close(fd);
    if (n <= 0) return false;
    text[n] = '\0';
    size_t hl = strlen(host);
    for (char *line = text; line && *line; ) {
        char *next = strchr(line, '\n');
        if (next) *next++ = '\0';
        char *p = line, *word[8];
        int nw = 0;
        while (nw < 8) {                         /* bosluklarla ayrilmis sozcukler */
            while (*p == ' ' || *p == '\t' || *p == '\r') p++;
            if (!*p || *p == '#') break;
            word[nw++] = p;
            while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '#') p++;
            bool comment = *p == '#';
            if (*p) *p++ = '\0';
            if (comment) break;
        }
        struct net_addr a;
        for (int i = 1; i < nw; i++)
            if (strlen(word[i]) == hl && !memcmp(word[i], host, hl) && net_parse_addr(word[0], &a) == 0
                && (!want || want == (a.v6 ? 6 : 4))) {
                *out = a;
                return true;
            }
        line = next;
    }
    return false;
}

/* Cevaptaki adres: data'da 16 bayt varsa IPv6 */
static void reply_addr(const struct ipc_msg *r, int64_t v4, struct net_addr *a) {
    memset(a, 0, sizeof *a);
    if (r->length == 16) { a->v6 = 1; memcpy(a->ip6, r->data, 16); }
    else a->ip = (uint32_t)v4;
}

/* Adresli istek: IPv6 ise data'ya, IPv4 ise arg[slot]'a konur */
static long call_addr(uint32_t type, int64_t a0, const struct net_addr *addr, int slot,
                      int64_t a2, int64_t a3, struct ipc_msg *r) {
    int err = connect_server();
    if (err < 0) return err;
    struct ipc_msg m;
    msg_init(&m, type);
    m.arg[0] = a0; m.arg[1] = 0; m.arg[2] = a2; m.arg[3] = a3;
    if (addr->v6) { memcpy(m.data, addr->ip6, 16); m.length = 16; }
    else m.arg[slot] = addr->ip;
    err = ipc_call(ag, &m, r);
    if (err < 0) { handle_close(ag); ag = -1; return err == -E_PIPE ? -E_NETUNREACH : err; }
    return r->arg[0];
}

static int resolve(const char *host, struct net_addr *a, int want) {
    if (net_parse_addr(host, a) == 0) return want == 4 && a->v6 ? -E_INVAL : want == 6 && !a->v6 ? -E_INVAL : 0;
    if (hosts_lookup(host, a, want == 46 ? 0 : want)) return 0;
    int err = connect_server();
    if (err < 0) return err;
    struct ipc_msg m, r;
    msg_init(&m, NET_RESOLVE);
    msg_set_text(&m, host);
    m.arg[0] = want == 6 ? NET_WANT_V6 : want == 46 ? NET_WANT_ANY : NET_WANT_V4;
    err = ipc_call(ag, &m, &r);
    if (err < 0) return err;
    if (r.arg[0] < 0) return (int)r.arg[0];
    reply_addr(&r, r.arg[1], a);
    return 0;
}

int net_resolve(const char *host, uint32_t *ip) {
    struct net_addr a;
    int e = resolve(host, &a, 4);
    if (e == 0) *ip = a.ip;
    return e;
}

int net_resolve_addr(const char *host, struct net_addr *a, int family) {
    return resolve(host, a, family == 4 ? 4 : family == 6 ? 6 : 46);
}

long net_ping(uint32_t ip, int seq, int timeout_ms) {
    struct ipc_msg r;
    return call(NET_PING, 0, ip, seq, timeout_ms, &r);
}

long net_ping_addr(const struct net_addr *a, int seq, int timeout_ms) {
    struct ipc_msg r;
    return call_addr(NET_PING, 0, a, 1, seq, timeout_ms, &r);
}

int net_connect_addr(int s, const struct net_addr *a, int port) {
    struct ipc_msg r;
    return (int)call_addr(NET_CONNECT, s, a, 1, port, 0, &r);
}

int net_accept_addr(int s, struct net_addr *a, int *port) {
    struct ipc_msg r;
    long n = call(NET_ACCEPT, s, 0, 0, 0, &r);
    if (n >= 0) { if (a) reply_addr(&r, r.arg[1], a); if (port) *port = (int)r.arg[2]; }
    return (int)n;
}

/* ---- IPv6 metni: "fec0::2", "2001:db8::1:2", "::ffff:1.2.3.4" ---- */
static int hexval(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

int net_parse_ip6(const char *s, uint8_t out[16]) {
    uint16_t g[8];
    int n = 0, gap = -1;                         /* gap: "::"nin yeri */
    if (s[0] == ':') { if (s[1] != ':') return -E_INVAL; s += 2; gap = 0; if (!*s) goto fill; }
    for (;;) {
        if (n >= 8) return -E_INVAL;
        const char *start = s;
        uint32_t v = 0;
        while (hexval(*s) >= 0 && s - start < 4) v = v << 4 | (uint32_t)hexval(*s++);
        if (*s == '.' && n <= 6) {               /* sonda IPv4 */
            uint32_t ip4;
            if (net_parse_ip(start, &ip4) < 0) return -E_INVAL;
            g[n++] = (uint16_t)(ip4 >> 16); g[n++] = (uint16_t)ip4;
            break;
        }
        if (s == start) return -E_INVAL;
        g[n++] = (uint16_t)v;
        if (!*s) break;
        if (*s++ != ':') return -E_INVAL;
        if (*s == ':') {
            if (gap >= 0) return -E_INVAL;
            gap = n; s++;
            if (!*s) break;
        }
    }
fill:
    if (gap < 0 ? n != 8 : n > 7) return -E_INVAL;
    uint16_t w[8] = { 0 };
    if (gap < 0) memcpy(w, g, sizeof w);
    else {
        for (int i = 0; i < gap; i++) w[i] = g[i];
        for (int i = gap; i < n; i++) w[8 - (n - i)] = g[i];
    }
    for (int i = 0; i < 8; i++) { out[2 * i] = (uint8_t)(w[i] >> 8); out[2 * i + 1] = (uint8_t)w[i]; }
    return 0;
}

char *net_ip6_str(const uint8_t a[16], char *out) {
    uint16_t w[8];
    for (int i = 0; i < 8; i++) w[i] = (uint16_t)(a[2 * i] << 8 | a[2 * i + 1]);
    int best = -1, blen = 1;                     /* en uzun sifir dizisi "::" olur (en az 2) */
    for (int i = 0; i < 8; ) {
        if (w[i]) { i++; continue; }
        int j = i;
        while (j < 8 && !w[j]) j++;
        if (j - i > blen) { best = i; blen = j - i; }
        i = j;
    }
    char *p = out;
    for (int i = 0; i < 8; i++) {
        if (i == best) { *p++ = ':'; if (i == 0) *p++ = ':'; i += blen - 1; continue; }
        p += snprintf(p, 6, "%x", w[i]);
        if (i < 7) *p++ = ':';
    }
    *p = '\0';
    return out;
}

int net_parse_addr(const char *s, struct net_addr *a) {
    memset(a, 0, sizeof *a);
    if (net_parse_ip(s, &a->ip) == 0) return 0;
    if (net_parse_ip6(s, a->ip6) == 0) { a->v6 = 1; return 0; }
    return -E_INVAL;
}

char *net_addr_str(const struct net_addr *a, char *out) {
    return a->v6 ? net_ip6_str(a->ip6, out) : net_ip_str(a->ip, out);
}

int net_set_dns(int index, uint32_t ip)      { struct ipc_msg r; return (int)call(NET_SET_DNS, index, ip, 0, 0, &r); }
int net_socket(int type)                     { struct ipc_msg r; return (int)call(NET_SOCKET, type, 0, 0, 0, &r); }
int net_connect(int s, uint32_t ip, int port) { struct ipc_msg r; return (int)call(NET_CONNECT, s, ip, port, 0, &r); }
int net_bind(int s, uint32_t ip, int port)   { struct ipc_msg r; return (int)call(NET_BIND, s, ip, port, 0, &r); }
int net_listen(int s)                        { struct ipc_msg r; return (int)call(NET_LISTEN, s, 0, 0, 0, &r); }
int net_close(int s)                         { struct ipc_msg r; return (int)call(NET_CLOSE, s, 0, 0, 0, &r); }

int net_accept(int s, uint32_t *ip, int *port) {
    struct ipc_msg r;
    long n = call(NET_ACCEPT, s, 0, 0, 0, &r);
    if (n >= 0) { if (ip) *ip = (uint32_t)r.arg[1]; if (port) *port = (int)r.arg[2]; }
    return (int)n;
}

int net_sockname(int s, uint32_t *ip, int *port) {
    struct ipc_msg r;
    long e = call(NET_SOCKNAME, s, 0, 0, 0, &r);
    if (e >= 0) { if (ip) *ip = (uint32_t)r.arg[1]; if (port) *port = (int)r.arg[2]; }
    return (int)e;
}

long net_sendto(int s, const void *data, size_t n, uint32_t ip, int port) {
    int err = connect_server();
    if (err < 0) return err;
    if (n > NET_BUF_SIZE) n = NET_BUF_SIZE;
    memcpy(buf, data, n);
    struct ipc_msg r;
    return call(NET_SEND, s, (int64_t)n, ip, port, &r);
}

long net_send(int s, const void *data, size_t n) {
    size_t done = 0;
    while (done < n) {                                   /* TCP: hepsi gidene kadar */
        long k = net_sendto(s, (const char *)data + done, n - done, 0, 0);
        if (k < 0) return done ? (long)done : k;
        if (k == 0) break;
        done += (size_t)k;
    }
    return (long)done;
}

long net_recvfrom(int s, void *out, size_t n, uint32_t *ip, int *port, int timeout_ms) {
    int err = connect_server();
    if (err < 0) return err;
    if (n > NET_BUF_SIZE) n = NET_BUF_SIZE;
    struct ipc_msg r;
    long k = call(NET_RECV, s, (int64_t)n, timeout_ms, 0, &r);
    if (k > 0) memcpy(out, buf, (size_t)k);
    if (k >= 0) { if (ip) *ip = (uint32_t)r.arg[2]; if (port) *port = (int)r.arg[3]; }
    return k;
}

long net_recv(int s, void *out, size_t n, int timeout_ms) { return net_recvfrom(s, out, n, NULL, NULL, timeout_ms); }

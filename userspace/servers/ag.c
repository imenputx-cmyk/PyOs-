/* ag - Ag sunucusu: TCP/IP (lwIP kutuphanesiyle).
 *
 * Ag karti surucusunden ("ag-karti") ham Ethernet cerceveleri alir ve verir.
 * Aradaki her seyi lwIP yapar: ARP, IP, ICMP (ping), UDP, TCP, DHCP (otomatik
 * IP adresi), DNS (ad cozme). IPv6 da acik: adres yonlendiricinin duyurusundan
 * kendiliginden alinir (SLAAC); soketler hem IPv4 hem IPv6 ile calisir. lwIP burada isletim sistemi katmani olmadan
 * (NO_SYS) calisir: her sey bu surecin tek mesaj dongusunde olur.
 *
 * Programlar "ag" adina NET_* istekleri gonderir (pyos/net.h). Bazi istekler
 * hemen cevaplanmaz: ornegin NET_RECV veri gelene kadar bekler. Bunun icin
 * istegin cevap tutamagi saklanir, sonra (veri gelince) cevap oraya gonderilir;
 * program o sirada uyur. */
#include <pyos.h>
#include <pyos/net.h>
#include "lwip/init.h"
#include "lwip/timeouts.h"
#include "lwip/netif.h"
#include "lwip/etharp.h"
#include "lwip/dhcp.h"
#include "lwip/dns.h"
#include "lwip/tcp.h"
#include "lwip/udp.h"
#include "lwip/raw.h"
#include "lwip/icmp.h"
#include "lwip/inet_chksum.h"
#include "lwip/prot/ip4.h"
#include "lwip/ethip6.h"
#include "lwip/prot/icmp6.h"
#include "netif/ethernet.h"

#define MAX_SOCKS    64
#define MAX_CLIENTS  32
#define UDP_QUEUE    16
#define BACKLOG      8
#define MAX_WAITS    16          /* ayni anda cozulen ad / ping */

/* ---- lwIP'in istedigi platform fonksiyonlari ---- */
static uint64_t rng;
uint32_t pyos_lwip_rand(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)rng; }
u32_t sys_now(void) { return (u32_t)uptime_ms(); }

/* ---- Ag karti ---- */
static int                srv, nic = -1;
static struct nic_shared *shared;
static uint32_t           rx_slot;
static struct netif       nif;
static uint64_t           mac;
static char               card[40];
static uint64_t           rx_packets, tx_packets, rx_bytes, tx_bytes;

/* ---- Istemciler ve soketler ---- */
struct client { uint64_t pid; int handle; uint8_t *buf; };

struct pending {                 /* cevabi bekletilen istek */
    int      reply;              /* -1: yok */
    uint32_t type;
    int64_t  arg[4];
    long     deadline;           /* ms (0: yok) */
};

struct udp_item { struct pbuf *p; ip_addr_t addr; uint16_t port; };

struct sock {
    bool            used;
    uint64_t        pid;
    int             type;        /* NET_TCP / NET_UDP */
    struct tcp_pcb *tcp;
    struct udp_pcb *udp;
    struct pbuf    *rx;          /* TCP: alinan, programa verilmemis veri */
    bool            peer_closed, listening;
    int             err;         /* baglanti hatasi (-E_...) */
    struct udp_item uq[UDP_QUEUE];
    int             uq_head, uq_n;
    int             backlog[BACKLOG], nbacklog;   /* kabul edilmeyi bekleyen baglantilar */
    struct pending  pend;
};

static struct client clients[MAX_CLIENTS];
static struct sock   socks[MAX_SOCKS];

struct wait {                    /* DNS ve ping istekleri */
    bool     used;
    int      reply;
    uint16_t seq;
    long     sent, deadline;
};
static struct wait     dns_waits[MAX_WAITS], ping_waits[MAX_WAITS];
static struct raw_pcb *ping_pcb, *ping6_pcb;
static const uint16_t  PING_ID = 0x5079;          /* "Py" */

static uint32_t to_host(const ip_addr_t *a) { return IP_IS_V6(a) ? 0 : lwip_ntohl(ip4_addr_get_u32(ip_2_ip4(a))); }
static void     to_lwip(ip_addr_t *a, uint32_t ip) { ip_addr_set_ip4_u32_val(*a, lwip_htonl(ip)); }

/* Istekteki adres: data'da 16 bayt varsa IPv6, yoksa arg'daki IPv4 */
static bool get_addr(const struct ipc_msg *m, int64_t v4, ip_addr_t *a) {
    if (m->length != 16) { to_lwip(a, (uint32_t)v4); return false; }
    ip_addr_set_zero_ip6(a);
    memcpy(ip_2_ip6(a)->addr, m->data, 16);
    ip6_addr_assign_zone(ip_2_ip6(a), IP6_UNICAST, &nif);   /* fe80:: adresleri bu kartta */
    return true;
}

/* Cevaba adres koy: IPv4 ise *v4'e, IPv6 ise data'ya */
static void put_addr(struct ipc_msg *m, const ip_addr_t *a, int64_t *v4) {
    if (a && IP_IS_V6(a)) { memcpy(m->data, ip_2_ip6(a)->addr, 16); m->length = 16; *v4 = 0; }
    else *v4 = a ? to_host(a) : 0;
}

/* Bekletilen cevabi gonder. addr verilirse a1 (ya da UDP'de a2) yerine o konur. */
static void answer_ex(int reply, uint32_t type, int64_t r, int64_t a1, int64_t a2, int64_t a3,
                      const ip_addr_t *addr, int slot) {
    if (reply < 0) return;
    struct ipc_msg m;
    msg_init(&m, type);
    m.arg[0] = r; m.arg[1] = a1; m.arg[2] = a2; m.arg[3] = a3;
    if (addr) put_addr(&m, addr, &m.arg[slot]);
    port_send_nb(reply, &m);
    handle_close(reply);
}

static void answer(int reply, uint32_t type, int64_t r, int64_t a1, int64_t a2, int64_t a3) {
    answer_ex(reply, type, r, a1, a2, a3, NULL, 1);
}

static struct client *client_of(uint64_t pid) {
    for (int i = 0; i < MAX_CLIENTS; i++) if (clients[i].pid == pid) return &clients[i];
    return NULL;
}

static int sock_id(struct sock *s) { return (int)(s - socks) + 1; }
static struct sock *sock_get(uint64_t pid, int64_t id) {
    if (id < 1 || id > MAX_SOCKS) return NULL;
    struct sock *s = &socks[id - 1];
    return s->used && s->pid == pid ? s : NULL;
}

static struct sock *sock_new(uint64_t pid, int type) {
    for (int i = 0; i < MAX_SOCKS; i++) {
        if (socks[i].used) continue;
        memset(&socks[i], 0, sizeof socks[i]);
        socks[i].used = true; socks[i].pid = pid; socks[i].type = type;
        socks[i].pend.reply = -1;
        return &socks[i];
    }
    return NULL;
}

static void finish_ex(struct sock *s, int64_t r, int64_t a1, int64_t a2, int64_t a3, const ip_addr_t *addr, int slot) {
    answer_ex(s->pend.reply, s->pend.type, r, a1, a2, a3, addr, slot);
    s->pend.reply = -1;
    s->pend.type = 0;
}

static void finish(struct sock *s, int64_t r, int64_t a1, int64_t a2, int64_t a3) {
    finish_ex(s, r, a1, a2, a3, NULL, 1);
}

static int map_err(err_t e) {
    switch (e) {
    case ERR_OK:       return 0;
    case ERR_MEM:      return -E_NOMEM;
    case ERR_TIMEOUT:  return -E_TIMEDOUT;
    case ERR_RTE:      return -E_NETUNREACH;
    case ERR_INPROGRESS: return -E_AGAIN;
    case ERR_USE:      return -E_ADDRINUSE;
    case ERR_ISCONN:   return -E_EXIST;
    case ERR_CONN:     return -E_NOTCONN;
    case ERR_ABRT:     return -E_CONNRESET;
    case ERR_RST:      return -E_CONNRESET;
    case ERR_CLSD:     return -E_NOTCONN;
    case ERR_ARG:      return -E_INVAL;
    default:           return -E_IO;
    }
}

/* ================= TCP ================= */

static void try_recv(struct sock *s);
static void try_send(struct sock *s);
static void try_accept(struct sock *s);

static err_t on_tcp_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err) {
    (void)pcb; (void)err;
    struct sock *s = &socks[(intptr_t)arg];
    if (!p) s->peer_closed = true;
    else if (!s->rx) s->rx = p;
    else pbuf_cat(s->rx, p);
    try_recv(s);
    return ERR_OK;
}

static err_t on_tcp_sent(void *arg, struct tcp_pcb *pcb, u16_t len) {
    (void)pcb; (void)len;
    try_send(&socks[(intptr_t)arg]);
    return ERR_OK;
}

static void on_tcp_err(void *arg, err_t err) {
    struct sock *s = &socks[(intptr_t)arg];
    s->tcp = NULL;                                   /* lwIP pcb'yi zaten sildi */
    s->err = err == ERR_RST && s->pend.type == NET_CONNECT ? -E_CONNREFUSED
           : err == ERR_ABRT && s->pend.type == NET_CONNECT ? -E_TIMEDOUT : map_err(err);
    s->peer_closed = true;
    if (s->pend.type == NET_RECV) try_recv(s);
    else if (s->pend.reply >= 0) finish(s, s->err, 0, 0, 0);
}

static err_t on_tcp_connected(void *arg, struct tcp_pcb *pcb, err_t err) {
    (void)pcb;
    struct sock *s = &socks[(intptr_t)arg];
    if (s->pend.type == NET_CONNECT) finish(s, map_err(err), 0, 0, 0);
    return ERR_OK;
}

static void tcp_setup(struct sock *s) {
    tcp_arg(s->tcp, (void *)(intptr_t)(s - socks));
    tcp_recv(s->tcp, on_tcp_recv);
    tcp_sent(s->tcp, on_tcp_sent);
    tcp_err(s->tcp, on_tcp_err);
}

static err_t on_tcp_accept(void *arg, struct tcp_pcb *newpcb, err_t err) {
    struct sock *l = &socks[(intptr_t)arg];
    if (err != ERR_OK || !newpcb) return ERR_VAL;
    struct sock *s = l->nbacklog < BACKLOG ? sock_new(l->pid, NET_TCP) : NULL;
    if (!s) { tcp_abort(newpcb); return ERR_ABRT; }
    s->tcp = newpcb;
    tcp_setup(s);
    l->backlog[l->nbacklog++] = sock_id(s);
    try_accept(l);
    return ERR_OK;
}

/* Bekleyen NET_RECV istegini mumkunse cevapla */
static void try_recv(struct sock *s) {
    if (s->pend.type != NET_RECV) return;
    struct client *c = client_of(s->pid);
    if (!c) { finish(s, -E_BADF, 0, 0, 0); return; }
    if (s->rx) {
        uint16_t max = (uint16_t)(s->pend.arg[1] < NET_BUF_SIZE ? s->pend.arg[1] : NET_BUF_SIZE - 1);
        if (max > s->rx->tot_len) max = s->rx->tot_len;
        uint16_t n = pbuf_copy_partial(s->rx, c->buf, max, 0);
        s->rx = pbuf_free_header(s->rx, n);
        if (s->tcp) tcp_recved(s->tcp, n);
        finish(s, n, 0, 0, 0);
    } else if (s->peer_closed) {
        finish(s, s->err && s->err != -E_NOTCONN ? s->err : 0, 0, 0, 0);
    }
}

static void try_send(struct sock *s) {
    if (s->pend.type != NET_SEND) return;
    struct client *c = client_of(s->pid);
    if (!c) { finish(s, -E_BADF, 0, 0, 0); return; }
    if (!s->tcp) { finish(s, s->err ? s->err : -E_NOTCONN, 0, 0, 0); return; }
    uint32_t len = (uint32_t)s->pend.arg[1];
    uint32_t room = tcp_sndbuf(s->tcp);
    if (room == 0 || tcp_sndqueuelen(s->tcp) >= TCP_SND_QUEUELEN - 4) return;   /* yer acilinca */
    uint32_t n = len < room ? len : room;
    if (n > 0xFFFF) n = 0xFFFF;
    err_t e = tcp_write(s->tcp, c->buf, (u16_t)n, TCP_WRITE_FLAG_COPY);
    if (e == ERR_MEM) return;
    tcp_output(s->tcp);
    finish(s, e == ERR_OK ? (int64_t)n : map_err(e), 0, 0, 0);
}

static void try_accept(struct sock *l) {
    if (l->pend.type != NET_ACCEPT || !l->nbacklog) return;
    int id = l->backlog[0];
    memmove(l->backlog, l->backlog + 1, sizeof(int) * (size_t)--l->nbacklog);
    struct sock *s = &socks[id - 1];
    uint16_t port = s->tcp ? s->tcp->remote_port : 0;
    finish_ex(l, id, 0, port, 0, s->tcp ? &s->tcp->remote_ip : NULL, 1);
}

/* ================= UDP ================= */

static void try_recv_udp(struct sock *s) {
    if (s->pend.type != NET_RECV || !s->uq_n) return;
    struct client *c = client_of(s->pid);
    if (!c) { finish(s, -E_BADF, 0, 0, 0); return; }
    struct udp_item *it = &s->uq[s->uq_head];
    uint16_t max = (uint16_t)(s->pend.arg[1] < NET_BUF_SIZE ? s->pend.arg[1] : NET_BUF_SIZE - 1);
    if (max > it->p->tot_len) max = it->p->tot_len;
    uint16_t n = pbuf_copy_partial(it->p, c->buf, max, 0);
    pbuf_free(it->p);
    ip_addr_t from = it->addr; uint16_t port = it->port;
    s->uq_head = (s->uq_head + 1) % UDP_QUEUE; s->uq_n--;
    finish_ex(s, n, 0, 0, port, &from, 2);
}

static void on_udp_recv(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port) {
    (void)pcb;
    struct sock *s = &socks[(intptr_t)arg];
    if (s->uq_n >= UDP_QUEUE) { pbuf_free(p); return; }        /* kuyruk dolu: dusur */
    s->uq[(s->uq_head + s->uq_n) % UDP_QUEUE] = (struct udp_item){ p, *addr, port };
    s->uq_n++;
    try_recv_udp(s);
}

/* ================= Soket kapatma ================= */

static void sock_close(struct sock *s) {
    if (!s->used) return;
    if (s->pend.reply >= 0) finish(s, -E_BADF, 0, 0, 0);
    if (s->tcp) {
        tcp_arg(s->tcp, NULL);
        if (s->listening) {
            tcp_accept(s->tcp, NULL);
        } else {
            tcp_recv(s->tcp, NULL); tcp_sent(s->tcp, NULL); tcp_err(s->tcp, NULL);
        }
        if (tcp_close(s->tcp) != ERR_OK) tcp_abort(s->tcp);
        s->tcp = NULL;
    }
    for (int i = 0; i < s->nbacklog; i++) sock_close(&socks[s->backlog[i] - 1]);
    if (s->udp) { udp_remove(s->udp); s->udp = NULL; }
    if (s->rx) { pbuf_free(s->rx); s->rx = NULL; }
    while (s->uq_n) { pbuf_free(s->uq[s->uq_head].p); s->uq_head = (s->uq_head + 1) % UDP_QUEUE; s->uq_n--; }
    s->used = false;
}

/* ================= Ping ve DNS ================= */

static u8_t on_ping_recv(void *arg, struct raw_pcb *pcb, struct pbuf *p, const ip_addr_t *addr) {
    (void)arg; (void)addr;
    uint16_t hlen = (uint16_t)ip_current_header_tot_len();        /* IPv4 ya da IPv6 basligi */
    struct icmp_echo_hdr e;                                      /* ICMPv6'da da ayni bicim */
    if (pbuf_copy_partial(p, &e, sizeof e, hlen) != sizeof e) return 0;
    uint8_t want = pcb == ping6_pcb ? ICMP6_TYPE_EREP : ICMP_ER;
    if (e.type != want || e.id != lwip_htons(PING_ID)) return 0;         /* bizim cevabimiz degil */
    uint16_t seq = lwip_ntohs(e.seqno);
    for (int i = 0; i < MAX_WAITS; i++) {
        struct wait *w = &ping_waits[i];
        if (!w->used || w->seq != seq) continue;
        answer(w->reply, NET_PING, uptime_ms() - w->sent, 0, 0, 0);
        w->used = false;
    }
    pbuf_free(p);
    return 1;                                                           /* yedik */
}

static int64_t start_ping(int reply, const ip_addr_t *to, uint16_t seq, long timeout) {
    struct raw_pcb *pcb = IP_IS_V6(to) ? ping6_pcb : ping_pcb;
    if (!pcb) return -E_NOMEM;
    struct wait *w = NULL;
    for (int i = 0; i < MAX_WAITS && !w; i++) if (!ping_waits[i].used) w = &ping_waits[i];
    if (!w) return -E_AGAIN;
    struct pbuf *p = pbuf_alloc(PBUF_IP, sizeof(struct icmp_echo_hdr) + 32, PBUF_RAM);
    if (!p) return -E_NOMEM;
    struct icmp_echo_hdr *e = p->payload;
    ICMPH_TYPE_SET(e, IP_IS_V6(to) ? ICMP6_TYPE_EREQ : ICMP_ECHO);
    ICMPH_CODE_SET(e, 0);
    e->id = lwip_htons(PING_ID);
    e->seqno = lwip_htons(seq);
    uint8_t *data = (uint8_t *)(e + 1);
    for (int i = 0; i < 32; i++) data[i] = (uint8_t)('a' + i % 26);
    e->chksum = 0;
    if (!IP_IS_V6(to)) e->chksum = inet_chksum(e, p->len);   /* ICMPv6: lwIP hesaplar (sahte baslikla) */
    err_t err = raw_sendto(pcb, p, to);
    pbuf_free(p);
    if (err != ERR_OK) return map_err(err);
    *w = (struct wait){ true, reply, seq, uptime_ms(), uptime_ms() + (timeout > 0 ? timeout : 2000) };
    return 0;
}

static void on_dns(const char *name, const ip_addr_t *addr, void *arg) {
    (void)name;
    struct wait *w = &dns_waits[(intptr_t)arg];
    if (!w->used) return;
    answer_ex(w->reply, NET_RESOLVE, addr ? 0 : -E_NOHOST, 0, 0, 0, addr, 1);
    w->used = false;
}

/* ================= Istekler ================= */

static int64_t attach(uint64_t pid, int h) {
    if (h < 0) return -E_BADF;
    if (mem_size(h) < NET_BUF_SIZE) { handle_close(h); return -E_INVAL; }
    struct client *c = client_of(pid);
    if (!c) for (int i = 0; i < MAX_CLIENTS && !c; i++) if (!clients[i].pid) c = &clients[i];
    if (!c) { handle_close(h); return -E_NOMEM; }
    if (c->pid) { mem_unmap(c->buf); handle_close(c->handle); }
    c->pid = 0;
    void *va = mem_map(h);
    if ((long)va < 0) { handle_close(h); return (long)va; }
    c->pid = pid; c->handle = h; c->buf = va;
    return 0;
}

static void defer(struct sock *s, struct ipc_msg *m, long timeout_ms) {
    s->pend.reply = m->reply;
    m->reply = -1;                                   /* simdi cevaplama */
    s->pend.type = m->type;
    memcpy(s->pend.arg, m->arg, sizeof s->pend.arg);
    s->pend.deadline = timeout_ms > 0 ? uptime_ms() + timeout_ms : 0;
}

/* Istegi isle: cevap hemen verilecekse r'yi ve resp'i doldurur ve true dondurur. */
static bool handle_request(struct ipc_msg *m, struct ipc_msg *resp) {
    uint64_t pid = m->sender;
    int64_t r = 0;
    msg_init(resp, m->type);
    struct sock *s = (m->type >= NET_CONNECT && m->type <= NET_CLOSE) || m->type == NET_SOCKNAME
                   ? sock_get(pid, m->arg[0]) : NULL;
    if (!s && ((m->type >= NET_CONNECT && m->type <= NET_CLOSE) || m->type == NET_SOCKNAME)) { r = -E_BADF; goto done; }
    if (s && s->pend.reply >= 0) { r = -E_AGAIN; goto done; }  /* ayni sokette bekleyen istek var */

    switch (m->type) {
    case NET_ATTACH:
        r = attach(pid, m->cap); m->cap = -1;
        break;
    case NET_INFO: {
        struct net_info in = { 0 };
        in.mac = mac;
        in.has_card = nic >= 0;
        in.link_up = netif_is_link_up(&nif);
        in.dhcp_bound = dhcp_supplied_address(&nif);
        in.ip = lwip_ntohl(ip4_addr_get_u32(netif_ip4_addr(&nif)));
        in.netmask = lwip_ntohl(ip4_addr_get_u32(netif_ip4_netmask(&nif)));
        in.gateway = lwip_ntohl(ip4_addr_get_u32(netif_ip4_gw(&nif)));
        for (int i = 0; i < 2; i++) in.dns[i] = to_host(dns_getserver((u8_t)i));
        strncpy_safe(in.card, card, sizeof in.card);
        for (int i = 0; i < 3 && i < LWIP_IPV6_NUM_ADDRESSES; i++) {
            u8_t st = netif_ip6_addr_state(&nif, i);
            in.ip6_state[i] = ip6_addr_isvalid(st) ? 2 : ip6_addr_istentative(st) ? 1 : 0;
            memcpy(in.ip6[i], netif_ip6_addr(&nif, i)->addr, 16);
        }
        in.rx_packets = rx_packets; in.tx_packets = tx_packets; in.rx_bytes = rx_bytes; in.tx_bytes = tx_bytes;
        memcpy(resp->data, &in, sizeof in);
        resp->length = sizeof in;
        break;
    }
    case NET_SOCKET: {
        int type = (int)m->arg[0];
        if (type != NET_TCP && type != NET_UDP) { r = -E_INVAL; break; }
        s = sock_new(pid, type);
        if (!s) { r = -E_NOMEM; break; }
        if (type == NET_TCP) s->tcp = tcp_new_ip_type(IPADDR_TYPE_ANY);     /* IPv4 ve IPv6 */
        else s->udp = udp_new_ip_type(IPADDR_TYPE_ANY);
        if (!s->tcp && !s->udp) { s->used = false; r = -E_NOMEM; break; }
        if (s->tcp) tcp_setup(s);
        else udp_recv(s->udp, on_udp_recv, (void *)(intptr_t)(s - socks));
        r = sock_id(s);
        break;
    }
    case NET_CONNECT: {
        ip_addr_t to;
        get_addr(m, m->arg[1], &to);
        uint16_t port = (uint16_t)m->arg[2];
        if (s->udp) { r = map_err(udp_connect(s->udp, &to, port)); break; }
        if (!s->tcp) { r = s->err ? s->err : -E_NOTCONN; break; }
        err_t e = tcp_connect(s->tcp, &to, port, on_tcp_connected);
        if (e != ERR_OK) { r = map_err(e); break; }
        defer(s, m, 0);                              /* lwIP kendi zaman asimini uygular */
        return false;
    }
    case NET_BIND: {
        ip_addr_t a;
        if (!get_addr(m, m->arg[1], &a) && !m->arg[1]) a = *IP_ANY_TYPE;   /* 0: IPv4 ve IPv6'nin hepsi */
        uint16_t port = (uint16_t)m->arg[2];
        r = s->tcp ? map_err(tcp_bind(s->tcp, &a, port)) : s->udp ? map_err(udp_bind(s->udp, &a, port)) : -E_INVAL;
        break;
    }
    case NET_LISTEN: {
        if (!s->tcp || s->listening) { r = -E_INVAL; break; }
        struct tcp_pcb *l = tcp_listen_with_backlog(s->tcp, BACKLOG);
        if (!l) { r = -E_NOMEM; break; }
        s->tcp = l;
        s->listening = true;
        tcp_arg(l, (void *)(intptr_t)(s - socks));
        tcp_accept(l, on_tcp_accept);
        break;
    }
    case NET_ACCEPT:
        if (!s->listening) { r = -E_INVAL; break; }
        defer(s, m, 0);
        try_accept(s);
        return false;
    case NET_SEND: {
        struct client *c = client_of(pid);
        uint32_t len = (uint32_t)m->arg[1];
        if (!c) { r = -E_BADF; break; }
        if (len > NET_BUF_SIZE) { r = -E_INVAL; break; }
        if (s->udp) {
            struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, (u16_t)len, PBUF_RAM);
            if (!p) { r = -E_NOMEM; break; }
            pbuf_take(p, c->buf, (u16_t)len);
            err_t e;
            if (m->arg[3]) { ip_addr_t to; get_addr(m, m->arg[2], &to); e = udp_sendto(s->udp, p, &to, (u16_t)m->arg[3]); }
            else e = udp_send(s->udp, p);
            pbuf_free(p);
            r = e == ERR_OK ? (int64_t)len : map_err(e);
            break;
        }
        if (len == 0) { r = 0; break; }
        defer(s, m, 0);
        try_send(s);
        return false;
    }
    case NET_RECV:
        defer(s, m, (long)m->arg[2]);
        if (s->udp) try_recv_udp(s); else try_recv(s);
        return false;
    case NET_CLOSE:
        sock_close(s);
        break;
    case NET_SOCKNAME:
        if (s->tcp)      { put_addr(resp, &s->tcp->local_ip, &resp->arg[1]); resp->arg[2] = s->tcp->local_port; }
        else if (s->udp) { put_addr(resp, &s->udp->local_ip, &resp->arg[1]); resp->arg[2] = s->udp->local_port; }
        break;
    case NET_RESOLVE: {
        char name[128];
        size_t n = m->length < sizeof name - 1 ? m->length : sizeof name - 1;
        memcpy(name, m->data, n); name[n] = '\0';
        struct wait *w = NULL;
        int wi = -1;
        for (int i = 0; i < MAX_WAITS && !w; i++) if (!dns_waits[i].used) { w = &dns_waits[i]; wi = i; }
        if (!w) { r = -E_AGAIN; break; }
        ip_addr_t addr;
        u8_t want = m->arg[0] == NET_WANT_V6 ? LWIP_DNS_ADDRTYPE_IPV6
                  : m->arg[0] == NET_WANT_ANY ? LWIP_DNS_ADDRTYPE_IPV4_IPV6 : LWIP_DNS_ADDRTYPE_IPV4;
        err_t e = dns_gethostbyname_addrtype(name, &addr, on_dns, (void *)(intptr_t)wi, want);
        if (e == ERR_OK) { put_addr(resp, &addr, &resp->arg[1]); break; }  /* zaten biliniyor */
        if (e != ERR_INPROGRESS) { r = e == ERR_VAL ? -E_NETUNREACH : -E_NOHOST; break; }
        *w = (struct wait){ true, m->reply, 0, uptime_ms(), 0 };
        m->reply = -1;
        return false;
    }
    case NET_SET_DNS: {
        if (m->arg[0] < 0 || m->arg[0] >= DNS_MAX_SERVERS) { r = -E_INVAL; break; }
        ip_addr_t a;
        to_lwip(&a, (uint32_t)m->arg[1]);
        dns_setserver((u8_t)m->arg[0], &a);
        break;
    }
    case NET_PING: {
        ip_addr_t to;
        get_addr(m, m->arg[1], &to);
        r = start_ping(m->reply, &to, (uint16_t)m->arg[2], (long)m->arg[3]);
        if (r == 0) { m->reply = -1; return false; }
        break;
    }
    default:
        r = -E_NOSYS;
    }
done:
    resp->arg[0] = r;
    return true;
}

/* ================= Ag karti ile konusma ================= */

static err_t link_output(struct netif *n, struct pbuf *p) {
    (void)n;
    if (!shared || p->tot_len > NIC_SLOT_SIZE) return ERR_IF;
    pbuf_copy_partial(p, shared->tx, p->tot_len, 0);
    struct ipc_msg m, r;
    msg_init(&m, NIC_SEND);
    m.arg[0] = p->tot_len;
    if (ipc_call(nic, &m, &r) < 0 || r.arg[0] < 0) return ERR_IF;
    tx_packets++; tx_bytes += p->tot_len;
    return ERR_OK;
}

static err_t netif_setup(struct netif *n) {
    n->name[0] = 'e'; n->name[1] = 'n';
    n->mtu = 1500;
    n->hwaddr_len = 6;
    for (int i = 0; i < 6; i++) n->hwaddr[i] = (uint8_t)(mac >> (8 * i));
    n->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET | NETIF_FLAG_MLD6;
    n->output = etharp_output;
    n->output_ip6 = ethip6_output;
    n->linkoutput = link_output;
    netif_set_hostname(n, "pyos");
    return ERR_OK;
}

static void on_status(struct netif *n) {
    static uint32_t last;
    uint32_t ip = lwip_ntohl(ip4_addr_get_u32(netif_ip4_addr(n)));
    if (!ip || ip == last) return;
    last = ip;
    uint32_t gw = lwip_ntohl(ip4_addr_get_u32(netif_ip4_gw(n)));
    uint32_t dns = to_host(dns_getserver(0));
    printf("ag: IP adresi %u.%u.%u.%u, ağ geçidi %u.%u.%u.%u, DNS %u.%u.%u.%u\n",
           ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255, gw >> 24, gw >> 16 & 255, gw >> 8 & 255, gw & 255,
           dns >> 24, dns >> 16 & 255, dns >> 8 & 255, dns & 255);
}

static void receive_frames(void) {
    while (shared && shared->rx_len[rx_slot]) {
        uint32_t len = shared->rx_len[rx_slot];
        __sync_synchronize();
        struct pbuf *p = pbuf_alloc(PBUF_RAW, (u16_t)len, PBUF_POOL);
        if (p) {
            pbuf_take(p, shared->rx[rx_slot], (u16_t)len);
            rx_packets++; rx_bytes += len;
            if (nif.input(p, &nif) != ERR_OK) pbuf_free(p);
        }
        shared->rx_len[rx_slot] = 0;                 /* yuva bosaldi */
        rx_slot = (rx_slot + 1) % NIC_SLOTS;
    }
}

static bool connect_card(void) {
    nic = name_wait("ag-karti", 8000);
    if (nic < 0) return false;
    struct ipc_msg m, r;
    msg_init(&m, NIC_INFO);
    if (ipc_call(nic, &m, &r) < 0) return false;
    mac = (uint64_t)r.arg[0];
    bool link = r.arg[1] != 0;
    size_t n = r.length < sizeof card - 1 ? r.length : sizeof card - 1;
    memcpy(card, r.data, n); card[n] = '\0';

    int h = mem_create(sizeof(struct nic_shared), 0);
    if (h < 0) return false;
    shared = mem_map(h);
    if ((long)shared < 0) return false;
    msg_init(&m, NIC_ATTACH);
    m.cap = h;
    if (ipc_call(nic, &m, &r) < 0 || r.arg[0] < 0) return false;
    msg_init(&m, NIC_SUBSCRIBE);
    m.cap = srv;
    if (ipc_call(nic, &m, &r) < 0 || r.arg[0] < 0) return false;

    rng = mac ^ (uint64_t)uptime_ms() * 2654435761u;
    lwip_init();
    netif_add(&nif, IP4_ADDR_ANY4, IP4_ADDR_ANY4, IP4_ADDR_ANY4, NULL, netif_setup, ethernet_input);
    netif_set_default(&nif);
    netif_set_status_callback(&nif, on_status);
    netif_create_ip6_linklocal_address(&nif, 1);    /* fe80::... (MAC adresinden) */
    nif.ip6_autoconfig_enabled = 1;                 /* yonlendirici duyurusundan genel adres */
    netif_set_up(&nif);
    if (link) netif_set_link_up(&nif);
    dhcp_start(&nif);

    ping_pcb = raw_new(IP_PROTO_ICMP);
    if (ping_pcb) { raw_recv(ping_pcb, on_ping_recv, NULL); raw_bind(ping_pcb, IP4_ADDR_ANY); }
    ping6_pcb = raw_new_ip6(IP6_NEXTH_ICMP6);
    if (ping6_pcb) {
        ping6_pcb->chksum_reqd = 1;                 /* ICMPv6 saglamasi sahte basliga baglidir */
        ping6_pcb->chksum_offset = 2;
        raw_recv(ping6_pcb, on_ping_recv, NULL);
        raw_bind(ping6_pcb, IP6_ADDR_ANY);
    }
    return true;
}

/* Her tikte: lwIP zamanlayicilari, sure asimlari, kapanan programlar */
static void tick(void) {
    sys_check_timeouts();
    long now = uptime_ms();
    for (int i = 0; i < MAX_SOCKS; i++) {
        struct sock *s = &socks[i];
        if (s->used && s->pend.reply >= 0 && s->pend.deadline && now >= s->pend.deadline)
            finish(s, -E_TIMEDOUT, 0, 0, 0);
    }
    for (int i = 0; i < MAX_WAITS; i++) {
        struct wait *w = &ping_waits[i];
        if (w->used && now >= w->deadline) { answer(w->reply, NET_PING, -E_TIMEDOUT, 0, 0, 0); w->used = false; }
    }
    static long last_check;
    if (now - last_check < 1000) return;
    last_check = now;
    static uint32_t shown;                           /* duyurulan IPv6 adresleri */
    for (int i = 1; i < LWIP_IPV6_NUM_ADDRESSES; i++) {
        bool ok = ip6_addr_isvalid(netif_ip6_addr_state(&nif, i));
        char text[NET_ADDR_STRLEN];
        if (ok && !(shown & 1u << i))
            printf("ag: IPv6 adresi %s\n", net_ip6_str((const uint8_t *)netif_ip6_addr(&nif, i)->addr, text));
        shown = ok ? shown | 1u << i : shown & ~(1u << i);
    }
    for (int i = 0; i < MAX_SOCKS; i++)
        if (socks[i].used && !proc_alive((long)socks[i].pid)) sock_close(&socks[i]);
    for (int i = 0; i < MAX_CLIENTS; i++) {
        struct client *c = &clients[i];
        if (c->pid && !proc_alive((long)c->pid)) { mem_unmap(c->buf); handle_close(c->handle); c->pid = 0; }
    }
}

int main(void) {
    srv = port_create();
    if (srv < 0) return 1;
    if (!connect_card()) return 0;                   /* ag karti yok: sessizce cik */
    if (name_register("ag", srv) < 0) { printf("ag: kayıt başarısız\n"); return 1; }
    timer_set(srv, 50, 50);

    for (;;) {
        struct ipc_msg m;
        if (port_recv(srv, &m) < 0) continue;
        switch (m.type) {
        case NIC_EV_RX:      receive_frames(); break;
        case NIC_EV_LINK:
            if (m.arg[0]) netif_set_link_up(&nif); else netif_set_link_down(&nif);
            printf("ag: bağlantı %s\n", m.arg[0] ? "kuruldu" : "koptu");
            break;
        case IPC_TYPE_TIMER: tick(); break;
        default: {
            struct ipc_msg resp;
            if (handle_request(&m, &resp) && m.reply >= 0) ipc_reply(&m, &resp);
        }
        }
        if (m.cap >= 0) handle_close(m.cap);
        if (m.reply >= 0) handle_close(m.reply);
        receive_frames();
        netif_poll(&nif);                            /* kendi adresimize gonderilenler */
    }
}

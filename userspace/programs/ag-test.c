/* ag-test - Ag yiginini dener. Karsida bir "yanki" (echo) sunucusu ister:
 *
 *   ag-test [adres] [tcp_port] [udp_port]     (varsayilan 10.0.2.2 7777 7778)
 *
 * QEMU'da 10.0.2.2 bilgisayarin kendisidir: tools/yanki_sunucu.py orada calisir. */
#include <pyos.h>

static int passed, total;
static void check(bool ok, const char *what, long detail) {
    total++;
    if (ok) passed++;
    printf("  %s %s", ok ? "\033[32mTAMAM\033[0m" : "\033[31mHATA \033[0m", what);
    if (!ok && detail < 0) printf(" (%s)", strerror((int)-detail));
    printf("\n");
}

static char out[200000], in[200000];

int main(int argc, char **argv) {
    uint32_t ip = NET_IP(10, 0, 2, 2);
    if (argc > 1 && net_resolve(argv[1], &ip) < 0) { printf("ag-test: %s bulunamadı\n", argv[1]); return 1; }
    int tcp_port = argc > 2 ? atoi(argv[2]) : 7777, udp_port = argc > 3 ? atoi(argv[3]) : 7778;
    long start = uptime_ms();

    /* 1) TCP: 200 KB gonder, yankisini al, karsilastir */
    for (size_t i = 0; i < sizeof out; i++) out[i] = (char)(i * 7 + i / 251);
    int s = net_socket(NET_TCP);
    long r = s < 0 ? s : net_connect(s, ip, tcp_port);
    check(r == 0, "TCP bağlantısı", r);
    if (r == 0) {
        r = net_send(s, out, sizeof out);
        check(r == (long)sizeof out, "TCP 200 KB gönderme", r);
        size_t got = 0;
        while (got < sizeof in) {
            long k = net_recv(s, in + got, sizeof in - got, 5000);
            if (k <= 0) { r = k; break; }
            got += (size_t)k;
        }
        check(got == sizeof in && memcmp(in, out, sizeof in) == 0, "TCP yankısı aynı", r);
        uint32_t lip; int lport;
        r = net_sockname(s, &lip, &lport);
        check(r == 0 && lip == NET_IP(10, 0, 2, 15) && lport > 0, "yerel adres ve port", r);
    }
    if (s >= 0) net_close(s);

    /* 2) UDP: gonder ve cevabi al */
    int u = net_socket(NET_UDP);
    r = u < 0 ? u : net_sendto(u, "merhaba udp", 11, ip, udp_port);
    check(r == 11, "UDP gönderme", r);
    uint32_t from = 0; int fport = 0;
    r = u < 0 ? u : net_recvfrom(u, in, sizeof in, &from, &fport, 3000);
    check(r == 11 && memcmp(in, "merhaba udp", 11) == 0 && from == ip && fport == udp_port, "UDP yankısı", r);

    /* 3) Kimsenin dinlemedigi port: UDP'de cevap gelmez -> zaman asimi */
    r = u < 0 ? u : net_sendto(u, "x", 1, ip, 9);
    r = net_recvfrom(u, in, sizeof in, NULL, NULL, 500);
    check(r == -E_TIMEDOUT, "UDP zaman aşımı", r == -E_TIMEDOUT ? 0 : r);
    if (u >= 0) net_close(u);

    /* 4) Kapali TCP portu: reddedilir */
    s = net_socket(NET_TCP);
    r = s < 0 ? s : net_connect(s, ip, 9);
    check(r == -E_CONNREFUSED, "kapalı port reddedildi", r == -E_CONNREFUSED ? 0 : r);
    if (s >= 0) net_close(s);

    /* 5) Kendi kendine: yerel sunucu + istemci (ayni surecte olmaz: dinle, sonra baska yoldan) */
    s = net_socket(NET_TCP);
    r = s < 0 ? s : net_bind(s, 0, 5555);
    if (r == 0) r = net_listen(s);
    check(r == 0, "port 5555'i dinleme", r);
    int s2 = net_socket(NET_TCP);
    r = s2 < 0 ? s2 : net_bind(s2, 0, 5555);
    check(r == -E_ADDRINUSE, "aynı port ikinci kez alınamaz", r == -E_ADDRINUSE ? 0 : r);
    if (s2 >= 0) net_close(s2);
    if (s >= 0) net_close(s);

    printf("ag-test: %d/%d geçti (%ld ms)\n", passed, total, uptime_ms() - start);
    return passed == total ? 0 : 1;
}

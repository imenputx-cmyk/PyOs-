/* ag-bilgi - Ag karti ve baglanti bilgileri (Unix'teki ifconfig / ip addr gibi).
 *
 *   ag-bilgi               bilgileri goster
 *   ag-bilgi dns 1.1.1.1   DNS sunucusunu elle ayarla (DHCP'nin verdigi yerine) */
#include <pyos.h>

int main(int argc, char **argv) {
    if (argc == 3 && strcmp(argv[1], "dns") == 0) {
        uint32_t ip;
        if (net_parse_ip(argv[2], &ip) < 0) { printf("ağ-bilgi: geçersiz adres: %s\n", argv[2]); return 1; }
        int e = net_set_dns(0, ip);
        if (e < 0) { printf("ağ-bilgi: %s\n", strerror(-e)); return 1; }
        printf("DNS sunucusu: %s\n", argv[2]);
        return 0;
    }
    if (argc > 1) { printf("Kullanım: ag-bilgi [dns <adres>]\n"); return 1; }
    struct net_info in;
    int err = net_info(&in);
    if (err < 0) { printf("ağ-bilgi: ağ sunucusuna ulaşılamadı: %s\n", strerror(-err)); return 1; }
    char a[16], b[16], c[16];
    printf("Kart:        %s\n", in.card);
    printf("MAC adresi:  %02x:%02x:%02x:%02x:%02x:%02x\n", (unsigned)(in.mac & 255), (unsigned)(in.mac >> 8 & 255),
           (unsigned)(in.mac >> 16 & 255), (unsigned)(in.mac >> 24 & 255), (unsigned)(in.mac >> 32 & 255), (unsigned)(in.mac >> 40 & 255));
    printf("Bağlantı:    %s\n", in.link_up ? "\033[32mvar\033[0m" : "\033[31myok\033[0m");
    for (int i = 0; i < 3; i++) {
        if (!in.ip6_state[i]) continue;
        char s6[NET_ADDR_STRLEN];
        printf("IPv6 adresi: %s%s\n", net_ip6_str(in.ip6[i], s6),
               in.ip6_state[i] == 1 ? " (deneniyor)" : i == 0 ? " (yerel)" : " (SLAAC)");
    }
    if (!in.ip) { printf("IP adresi:   henüz yok (DHCP bekleniyor)\n"); return 0; }
    printf("IP adresi:   %s / %s %s\n", net_ip_str(in.ip, a), net_ip_str(in.netmask, b), in.dhcp_bound ? "(DHCP)" : "");
    printf("Ağ geçidi:   %s\n", net_ip_str(in.gateway, c));
    printf("DNS:         %s", net_ip_str(in.dns[0], a));
    if (in.dns[1]) printf(", %s", net_ip_str(in.dns[1], b));
    printf("\nAlınan:      %lu paket, %lu KiB\n", (unsigned long)in.rx_packets, (unsigned long)(in.rx_bytes / 1024));
    printf("Gönderilen:  %lu paket, %lu KiB\n", (unsigned long)in.tx_packets, (unsigned long)(in.tx_bytes / 1024));
    return 0;
}

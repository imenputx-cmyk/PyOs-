/* pyos/net.h - Ag protokolleri.
 *
 * Iki katman var:
 *  1) Ag karti surucusu ("ag-karti", ornegin e1000) <-> ag sunucusu ("ag"):
 *     ham Ethernet cerceveleri. Cerceveler paylasilan bellekte durur
 *     (struct nic_shared): surucu gelen cerceveyi bos bir "rx" yuvasina koyar,
 *     uzunlugunu yazar ve sunucuya NIC_EV_RX gonderir. Sunucu okuyunca
 *     uzunlugu 0 yapar (yuva bosaldi). Gonderirken sunucu cerceveyi "tx"
 *     yuvasina koyar ve NIC_SEND ile surucuye verir.
 *  2) Ag sunucusu ("ag") <-> programlar: TCP/UDP soketleri, ad cozme (DNS),
 *     ping. Veri, programin paylasilan tamponundan (NET_ATTACH) tasinir.
 *     Programlar bunu dogrudan degil, <pyos.h>'deki net_* fonksiyonlariyla kullanir. */
#pragma once
#include <stdint.h>

/* ================= 1) Ag karti ================= */
#define NIC_INFO      1   /* -> arg0 = MAC adresi (alt 48 bit), arg1 = baglanti var mi, data = kart adi */
#define NIC_ATTACH    2   /* cap = paylasilan bellek (struct nic_shared) */
#define NIC_SUBSCRIBE 3   /* cap = olaylarin gidecegi port */
#define NIC_SEND      4   /* arg0 = bayt (tx yuvasindaki cerceve) -> 0 ya da -hata */

#define NIC_EV_RX     0x300   /* yeni cerceve(ler) var */
#define NIC_EV_LINK   0x301   /* arg0 = 1 baglandi / 0 koptu */

#define NIC_SLOTS     64
#define NIC_SLOT_SIZE 2048
struct nic_shared {
    volatile uint32_t rx_len[NIC_SLOTS];            /* 0 = bos yuva */
    uint8_t           rx[NIC_SLOTS][NIC_SLOT_SIZE];
    uint8_t           tx[NIC_SLOT_SIZE];
};

/* ================= 2) Ag sunucusu ================= */
#define NET_ATTACH   1   /* cap = paylasilan tampon (NET_BUF_SIZE)                         */
#define NET_INFO     2   /* -> data = struct net_info                                        */
#define NET_SOCKET   3   /* arg0 = NET_TCP / NET_UDP -> soket numarasi                       */
#define NET_CONNECT  4   /* arg0 = soket, arg1 = IPv4, arg2 = port (TCP: baglanana kadar bekler) */
#define NET_BIND     5   /* arg0 = soket, arg1 = IPv4 (0 = hepsi), arg2 = port (0 = herhangi)  */
#define NET_LISTEN   6   /* arg0 = soket                                                     */
#define NET_ACCEPT   7   /* arg0 = soket -> yeni soket; arg1 = karsi IPv4, arg2 = karsi port    */
#define NET_SEND     8   /* arg0 = soket, arg1 = bayt (tamponun basindan); UDP: arg2 = IPv4,
                            arg3 = port (0: connect ile verilen adres) -> gonderilen bayt       */
#define NET_RECV     9   /* arg0 = soket, arg1 = en fazla bayt, arg2 = zaman asimi ms (0 = sonsuz)
                            -> bayt (0: TCP baglantisi kapandi); UDP: arg2 = gonderen IPv4, arg3 = port */
#define NET_CLOSE    10  /* arg0 = soket                                                     */
#define NET_RESOLVE  11  /* data = bilgisayar adi, arg0 = NET_WANT_* -> arg1 = IPv4 (ya da IPv6) */
#define NET_PING     12  /* arg1 = IPv4, arg2 = sira no, arg3 = zaman asimi ms -> sure (ms)  */
#define NET_SOCKNAME 13  /* arg0 = soket -> arg1 = yerel IPv4, arg2 = yerel port              */
#define NET_SET_DNS  14  /* arg0 = sira (0, 1), arg1 = DNS sunucusunun IPv4'u                  */

/* IPv6: istekte adres arg1 yerine data'da 16 bayt olarak gider (length = 16); cevapta da
 * (NET_ACCEPT, NET_RECV, NET_RESOLVE, NET_SOCKNAME) adres IPv6 ise data'dadir, arg1/arg2 = 0. */
#define NET_WANT_V4   0   /* NET_RESOLVE: sadece IPv4 */
#define NET_WANT_V6   6   /* sadece IPv6 */
#define NET_WANT_ANY 46   /* once IPv4, yoksa IPv6 */

#define NET_TCP      1
#define NET_UDP      2
#define NET_BUF_SIZE (64 * 1024)

/* IPv4 adresleri bu protokolde tek sayidir: 10.0.2.15 = 10 << 24 | 0 << 16 | 2 << 8 | 15 */
#define NET_IP(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))

struct net_info {
    uint64_t mac;
    uint32_t ip, netmask, gateway, dns[2];
    uint8_t  link_up, dhcp_bound, has_card;
    char     card[40];
    uint64_t rx_packets, tx_packets, rx_bytes, tx_bytes;
    uint8_t  ip6[3][16];          /* IPv6 adresleri (0: yerel "fe80::", 1-2: SLAAC) */
    uint8_t  ip6_state[3];        /* 0 yok, 1 deneniyor, 2 gecerli */
};

/* Programlarda IPv4 ya da IPv6 adres */
struct net_addr {
    int      v6;                  /* 0: IPv4 (ip), 1: IPv6 (ip6) */
    uint32_t ip;
    uint8_t  ip6[16];
};
#define NET_ADDR_STRLEN 46

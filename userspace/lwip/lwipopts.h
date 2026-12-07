/* lwipopts.h - lwIP ayarlari (PyOs "ag" sunucusu).
 * Tek gorevli, isletim sistemi katmani olmadan (NO_SYS) calisir: sunucu mesaj
 * dongusunde gelen cerceveleri lwIP'e verir, zamanlayicilari calistirir ve
 * lwIP'in "ham" (raw) arayuzunu kullanir. */
#pragma once

#define NO_SYS                     1
#define SYS_LIGHTWEIGHT_PROT       0
#define LWIP_NETCONN               0
#define LWIP_SOCKET                0
#define LWIP_IPV4                  1
#define LWIP_IPV6                  1          /* IPv4 ile birlikte (cift yigin) */

/* Bellek: C kutuphanemizin malloc/free'si */
#define MEM_LIBC_MALLOC            1
#define MEMP_MEM_MALLOC            1
#define MEM_ALIGNMENT              8

#define LWIP_ARP                   1
#define LWIP_ETHERNET              1
#define LWIP_ICMP                  1
#define LWIP_RAW                   1
#define LWIP_UDP                   1
#define LWIP_TCP                   1
#define LWIP_DHCP                  1
#define LWIP_DNS                   1
#define DNS_MAX_SERVERS            2
#define LWIP_DHCP_DOES_ACD_CHECK   0
#define LWIP_IPV6_AUTOCONFIG       1          /* SLAAC: yonlendiricinin duyurusundan adres */
#define LWIP_IPV6_MLD              1
#define LWIP_IPV6_DHCP6            0
#define LWIP_ND6_ALLOW_RA_UPDATES  1
#define LWIP_NETIF_LOOPBACK        1          /* kendi adresine giden paketler (ayni bilgisayarda sunucu) */
#define IPV6_FRAG_COPYHEADER       1          /* 64 bit isaretciler parca basligina sigmaz */
#define LWIP_ACD                   0

#define MEMP_NUM_TCP_PCB           32
#define MEMP_NUM_TCP_PCB_LISTEN    8
#define MEMP_NUM_UDP_PCB           16
#define MEMP_NUM_RAW_PCB           8
#define MEMP_NUM_SYS_TIMEOUT       16
#define PBUF_POOL_SIZE             64

#define TCP_MSS                    1460
#define LWIP_WND_SCALE             1          /* 64 KiB'tan buyuk pencere */
#define TCP_RCV_SCALE              3
#define TCP_WND                    (256 * 1024)
#define TCP_SND_BUF                (24 * TCP_MSS)
#define TCP_SND_QUEUELEN           (4 * TCP_SND_BUF / TCP_MSS)
#define TCP_LISTEN_BACKLOG         1
#define LWIP_TCP_KEEPALIVE         1

#define LWIP_NETIF_STATUS_CALLBACK 1
#define LWIP_NETIF_LINK_CALLBACK   1
#define LWIP_NETIF_HOSTNAME        1
#define LWIP_CHECKSUM_ON_COPY      1

#define LWIP_STATS                 0
#define LWIP_DEBUG                 0

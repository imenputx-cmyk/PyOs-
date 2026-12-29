/* pyos/syscalls.h - Sistem cagrisi numaralari (cekirdek ve programlar ortak kullanir).
 *
 * Kullanici programi cekirdekten bir sey istemek icin:
 *   rax = cagri numarasi, rdi/rsi/rdx = argumanlar
 *   int 0x80
 *   sonuc rax'ta doner (negatif = hata kodu)
 * 5. asamada bunlarin uzerine POSIX uyumlu bir C kutuphanesi kuracagiz. */
#pragma once
#include <stdint.h>

#define SYS_EXIT          0   /* exit(kod)                                  */
#define SYS_WRITE         1   /* write(fd, tampon, uzunluk) - hata ayiklama konsolu */
#define SYS_YIELD         2   /* sirani birak                               */
#define SYS_SLEEP_MS      3   /* sleep_ms(ms)                               */
#define SYS_GETPID        4   /* surec numarasi                             */
#define SYS_UPTIME_MS     5   /* acilistan beri gecen ms                    */
#define SYS_CPU_ID        6   /* su an hangi cekirdekte calisiyor           */

/* ---- 4. asama: mesajlasma (IPC) ve kullanici alani suruculeri ---- */
#define SYS_PORT_CREATE  10   /* yeni port -> tutamak (alma hakki)          */
#define SYS_PORT_SEND    11   /* (tutamak, mesaj*, bayraklar)               */
#define SYS_PORT_RECV    12   /* (tutamak, mesaj*, bayraklar)               */
#define SYS_HANDLE_CLOSE 13   /* (tutamak)                                  */
#define SYS_PORT_ALIVE   14   /* (tutamak) -> 1 canli, 0 olu                */
#define SYS_IRQ_BIND     15   /* (irq, tutamak): kesmeyi porta mesaj yap    */
#define SYS_IO_IN        16   /* (port, genislik)  - izin verilen portlar   */
#define SYS_IO_OUT       17   /* (port, genislik, deger)                    */
#define SYS_SPAWN        18   /* (ad*, uzunluk) -> surec numarasi           */
#define SYS_WAIT         19   /* (surec numarasi) -> cikis kodu (cokerse -1)  */
#define SYS_PORT_CALL    20   /* (tutamak, mesaj*, cevap_portu): gonder + cevabi bekle      */
#define SYS_PORT_REPLY_WAIT 21 /* (cevap_tutamagi, mesaj*, alma_portu): cevapla + siradakini bekle */

/* ---- 5. asama: disk suruculeri, paylasilan bellek, programlari diskten calistirma ---- */
#define SYS_SPAWN_ELF    22   /* (struct spawn_req*) -> surec numarasi      */
#define SYS_MEM_CREATE   23   /* (bayt, bayraklar) -> bellek nesnesi tutamagi */
#define SYS_MEM_MAP      24   /* (tutamak) -> adres (oku + yaz)             */
#define SYS_MEM_UNMAP    25   /* (adres)                                    */
#define SYS_MEM_PHYS     26   /* (tutamak, konum) -> fiziksel adres (DMA izni) */
#define SYS_MMIO_MAP     27   /* (fiziksel adres, boyut) -> adres (aygitin BAR'i icinde) */
#define SYS_PCI_INFO     28   /* (struct pci_info*) - surucunun aygiti      */
#define SYS_PCI_READ     29   /* (konum, genislik) -> deger                 */
#define SYS_PCI_WRITE    30   /* (konum, genislik, deger)                   */
#define SYS_IRQ_BIND_MSI 31   /* (tutamak): aygitin MSI kesmesini porta bagla */
#define SYS_MEM_SIZE     32   /* (tutamak) -> bayt                          */
#define SYS_PROC_ALIVE   33   /* (surec numarasi) -> 1 calisiyor, 0 bitti   */
#define SYS_TIME         34   /* -> Unix zamani (saniye, UTC)               */

/* ---- 6. asama: masaustu ---- */
#define SYS_TIMER        35   /* (tutamak, ms, tekrar_ms): ms sonra porta IPC_TYPE_TIMER (0 = iptal) */
#define SYS_FB_INFO      36   /* (struct fb_info*) ekran boyutu             */
#define SYS_FB_MAP       37   /* -> ekran belleginin adresi (sadece izinli surec; konsol cizmeyi birakir) */

/* ---- Eksikler ---- */
#define SYS_KILL         38   /* (surec numarasi): alt sureci (ya da kendini) durdur; cikis kodu 130 */
#define SYS_ENTROPY      40   /* (tampon, bayt <= 256): rastgelelik havuzundan tohum (kesme
                                 zamanlari + varsa RDRAND/RDSEED); sifreleme ureteclerini tohumlamak icin */
#define SYS_FB_MODE      39   /* (gen., yuk.): ekran cozunurlugunu degistir (sadece ekrani tutan surec);
                                 sonra SYS_FB_INFO + SYS_FB_MAP ile yeni ekran bellegi alinir */

#define EXIT_KILLED      130  /* durdurulan surecin cikis kodu (Ctrl+C) */

#define MEM_CONTIGUOUS   1    /* fiziksel olarak art arda sayfalar (DMA icin) */
#define SPAWN_ARGS_MAX   2048 /* arguman + ortam blogunun en buyuk boyutu */

struct fb_info { uint32_t width, height, pitch, bpp; };   /* pitch: satir basina bayt */

/* SYS_SPAWN_ELF istegi. args: "ad\0arg1\0...\0" [+ "\0" + "AD=DEGER\0..."] */
struct spawn_req {
    uint64_t name, name_len;
    uint64_t elf, elf_size;
    uint64_t args, args_len;
};

/* Hata kodlari (POSIX'teki errno degerleriyle ayni) */
#define E_PERM     1       /* izin yok */
#define E_NOENT    2       /* boyle bir sey yok */
#define E_SRCH     3       /* boyle bir surec yok */
#define E_INTR     4       /* bekleme yarida kesildi (surec durduruluyor) */
#define E_BADF     9       /* gecersiz tutamak / dosya numarasi */
#define E_AGAIN   11       /* simdi olmaz, sonra tekrar dene */
#define E_NOMEM   12       /* bellek yetmedi */
#define E_FAULT   14       /* gecersiz bellek adresi */
#define E_BUSY    16       /* mesgul (baska biri kullaniyor) */
#define E_EXIST   17       /* zaten var */
#define E_INVAL   22       /* gecersiz arguman */
#define E_MFILE   24       /* tutamak tablosu dolu */
#define E_PIPE    32       /* karsi taraf yok (port oldu / gonderen kalmadi) */
#define E_NOSYS   38       /* boyle bir cagri yok */
#define E_IO       5       /* giris/cikis (donanim) hatasi */
#define E_NOEXEC   8       /* calistirilabilir dosya degil */
#define E_XDEV    18       /* farkli diskler arasinda */
#define E_NOTDIR  20       /* klasor degil */
#define E_ISDIR   21       /* bu bir klasor */
#define E_NOSPC   28       /* diskte yer kalmadi */
#define E_NAMETOOLONG 36   /* ad cok uzun */
#define E_ADDRINUSE  98    /* adres (port) kullanimda */
#define E_NETUNREACH 101   /* aga ulasilamiyor */
#define E_CONNRESET  104   /* baglanti karsi tarafca kesildi */
#define E_NOTCONN    107   /* bagli degil */
#define E_TIMEDOUT   110   /* sure doldu */
#define E_CONNREFUSED 111  /* baglanti reddedildi */
#define E_HOSTUNREACH 113  /* bilgisayara ulasilamiyor */
#define E_NOHOST     200   /* bu ad bulunamadi (DNS) - PyOs'a ozel */
#define E_NOTEMPTY 39      /* klasor bos degil */

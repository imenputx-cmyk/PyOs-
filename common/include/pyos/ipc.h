/* pyos/ipc.h - Surecler arasi mesajlasma (IPC).
 *
 * PORT: Mesajlarin biriktigi posta kutusu. Bir portun tek bir sahibi (alma
 *       hakki) vardir; gonderme hakkina sahip herkes ona mesaj atabilir.
 * TUTAMAK (handle): Surecin bir porta erisimini temsil eden kucuk bir sayi.
 *       Tutamaklar mesajla baska surece verilebilir: alan taraf o porta
 *       gonderme hakki kazanir. Bu bir "yetki" (capability) sistemidir:
 *       tutamagi olmayan bir porta asla ulasamaz.
 *
 * Her surec 0 numarali tutamakla dogar: isim sunucusuna gonderme hakki. */
#pragma once
#include <stdint.h>

#define IPC_DATA_MAX   192
#define IPC_NO_HANDLE  (-1)
#define IPC_NONBLOCK   1          /* bekleme: hemen E_AGAIN don */
#define IPC_MAX_HANDLES 64

#define BOOTSTRAP_HANDLE 0        /* isim sunucusu */

struct ipc_msg {
    uint32_t type;                /* mesaj turu (protokole gore) */
    uint32_t length;              /* data[] icinde kullanilan bayt */
    uint64_t sender;              /* gonderen surec (cekirdek doldurur, 0 = cekirdek) */
    int32_t  cap;                 /* devredilecek bir tutamak (yoksa -1) */
    int32_t  reply;               /* cevabin gonderilecegi port (yoksa -1) */
    int64_t  arg[4];              /* kucuk degerler */
    uint8_t  data[IPC_DATA_MAX];  /* metin vb. */
};

/* Cekirdegin gonderdigi ozel mesajlar */
#define IPC_TYPE_IRQ  0xFFFF0001u /* donanim kesmesi geldi: arg[0] = IRQ numarasi */
#define IPC_TYPE_TIMER 0xFFFF0002u /* zamanlayici doldu: arg[0] = kac kez (okunmadan birikenler) */

/* Cevap mesajlarinda arg[0] genellikle sonuc / hata kodudur. */

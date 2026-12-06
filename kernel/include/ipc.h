/* ipc.h - Cekirdegin mesajlasma (IPC) altyapisi.
 * Protokol tanimlari: common/include/pyos/ipc.h */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <spinlock.h>
#include <pyos/ipc.h>

#define RIGHT_RECV 1
#define RIGHT_SEND 2

struct port;

struct handle { struct port *port; uint8_t rights; };

/* Her surecin (ve cekirdegin) bir tutamak tablosu vardir. */
struct handle_table {
    spinlock_t    lock;
    struct handle slots[IPC_MAX_HANDLES];
};

extern struct handle_table kernel_handles;

void ipc_init(void);
struct handle_table *ipc_current_table(void);   /* mevcut gorevin tablosu */

/* Hepsi tutamak numarasi ya da -hata dondurur. "sender" mesajdaki gonderen bilgisi. */
int  ipc_port_create(struct handle_table *ht);
int  ipc_send(struct handle_table *ht, int h, struct ipc_msg *msg, int flags, uint64_t sender);
int  ipc_recv(struct handle_table *ht, int h, struct ipc_msg *out, int flags);
int  ipc_close(struct handle_table *ht, int h);
/* Istek/cevap icin birlesik islemler (dogrudan devir ile hizli) */
int  ipc_call(struct handle_table *ht, int h, struct ipc_msg *msg, int reply_h, uint64_t sender);
int  ipc_reply_wait(struct handle_table *ht, int reply_h, struct ipc_msg *msg, int recv_h, uint64_t sender);
int  ipc_port_alive(struct handle_table *ht, int h);
void ipc_close_all(struct handle_table *ht);
int  ipc_handle_count(struct handle_table *ht);

/* Isim sunucusu baglantisi (bootstrap) */
void ipc_give_bootstrap(struct handle_table *ht, bool receive_right);

/* Donanim kesmelerini porta baglama (kullanici alani suruculeri icin) */
int  ipc_irq_bind(struct handle_table *ht, uint8_t irq, int h);
uint64_t ipc_irq_count(uint8_t irq);

/* Cekirdek gorevleri icin istemci yardimcilari (kclient.c) */
int  kipc_call(int h, struct ipc_msg *req, struct ipc_msg *resp);
int  kname_lookup(const char *name);
int  kname_list(char *buf, int size);

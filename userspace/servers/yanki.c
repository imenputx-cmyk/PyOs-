/* yanki - Yanki (echo) sunucusu: gelen mesaji aynen geri gonderir.
 * ipc-test programi mesajlasma hizini olcmek icin bunu kullanir. */
#include <pyos.h>

#define YANKI_ECHO 1
#define YANKI_QUIT 2

int main(void) {
    /* Birden fazla ipc-test ayni anda calisabilsin diye adimiza surec numaramizi ekliyoruz. */
    char name[32];
    snprintf(name, sizeof name, "yanki-%ld", getpid());
    int port = port_create();
    if (port < 0 || name_register(name, port) < 0) {
        printf("yanki: başlatılamadı (zaten çalışıyor olabilir)\n");
        return 1;
    }
    /* Klasik sunucu dongusu: cevapla ve ayni cagrida siradaki istegi bekle. */
    struct ipc_msg m;
    int reply = IPC_NO_HANDLE;
    for (;;) {
        if (port_reply_wait(reply, &m, port) < 0) { reply = IPC_NO_HANDLE; continue; }
        reply = m.reply;
        m.arg[0]++;                      /* cevabin gercekten islendigini gostermek icin */
        if (m.type == YANKI_QUIT) {
            m.reply = IPC_NO_HANDLE;
            port_send(reply, &m);
            handle_close(reply);
            return 0;
        }
    }
}

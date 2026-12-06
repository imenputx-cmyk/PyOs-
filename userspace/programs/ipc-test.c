/* ipc-test - Surecler arasi mesajlasma hiz testi.
 * yanki sunucusunu baslatir, isim sunucusundan bulur ve binlerce istek/cevap
 * gonderip ortalama gidis-donus suresini olcer. */
#include <pyos.h>

#define YANKI_ECHO 1
#define YANKI_QUIT 2
#define ROUNDS     20000

int main(void) {
    long pid = spawn("yanki");
    if (pid < 0) { printf("ipc-test: yanki başlatılamadı (%ld)\n", pid); return 1; }
    char name[32];
    snprintf(name, sizeof name, "yanki-%ld", pid);
    int h = name_wait(name, 2000);
    if (h < 0) { printf("ipc-test: yanki bulunamadı (%d)\n", h); return 1; }
    printf("ipc-test: %s sunucusu bulundu, tutamak %d\n", name, h);

    struct ipc_msg req, resp;
    msg_init(&req, YANKI_ECHO);
    msg_set_text(&req, "Merhaba yankı!");

    long start = uptime_ms();
    for (int i = 0; i < ROUNDS; i++) {
        req.arg[0] = i;
        int err = ipc_call(h, &req, &resp);
        if (err || resp.arg[0] != i + 1) {
            printf("ipc-test: %d. turda hata (%d, %ld)\n", i, err, (long)resp.arg[0]);
            return 1;
        }
    }
    long ms = uptime_ms() - start;
    if (ms == 0) ms = 1;
    printf("ipc-test: %d istek/cevap %ld ms sürdü -> %ld ns/gidiş-dönüş, saniyede ~%ld çağrı\n",
           ROUNDS, ms, ms * 1000000 / ROUNDS, (long)ROUNDS * 1000 / ms);
    printf("ipc-test: cevap metni: \"%.*s\"\n", (int)resp.length, resp.data);

    msg_init(&req, YANKI_QUIT);
    ipc_call(h, &req, &resp);
    wait_pid(pid);
    printf("ipc-test: yanki kapandı, test bitti.\n");
    return 0;
}

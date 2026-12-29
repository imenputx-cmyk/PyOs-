/* ipc.c - Mesajlasma yardimcilari: istek/cevap ve isim sunucusu. */
#include <pyos.h>

static int reply_port = -1;      /* bu surecin cevap portu (ilk kullanimda acilir) */

void msg_init(struct ipc_msg *m, uint32_t type) {
    memset(m, 0, sizeof *m);
    m->type = type;
    m->cap = m->reply = IPC_NO_HANDLE;
}

void msg_set_text(struct ipc_msg *m, const char *text) {
    size_t n = strlen(text);
    if (n > IPC_DATA_MAX) n = IPC_DATA_MAX;
    memcpy(m->data, text, n);
    m->length = (uint32_t)n;
}

int ipc_call(int h, struct ipc_msg *req, struct ipc_msg *resp) {
    if (reply_port < 0) {
        reply_port = port_create();
        if (reply_port < 0) return reply_port;
    }
    /* Cekirdek karsi tarafa cevap portumuza gonderme hakki verir, sonra cevabi bekler. */
    *resp = *req;
    return port_call(h, resp, reply_port);
}

int ipc_reply(struct ipc_msg *req, struct ipc_msg *resp) {
    if (req->reply < 0) return -E_BADF;
    int err = port_send(req->reply, resp);
    handle_close(req->reply);         /* her istekte yeni tutamak gelir: kapatmazsak tablo dolar */
    req->reply = IPC_NO_HANDLE;
    return err;
}

int name_register(const char *name, int port) {
    struct ipc_msg req, resp;
    msg_init(&req, NAME_REGISTER);
    msg_set_text(&req, name);
    req.cap = port;
    int err = ipc_call(BOOTSTRAP_HANDLE, &req, &resp);
    return err ? err : (int)resp.arg[0];
}

int name_lookup(const char *name) {
    struct ipc_msg req, resp;
    msg_init(&req, NAME_LOOKUP);
    msg_set_text(&req, name);
    int err = ipc_call(BOOTSTRAP_HANDLE, &req, &resp);
    if (err) return err;
    if (resp.arg[0] < 0) return (int)resp.arg[0];
    return resp.cap;
}

int name_wait(const char *name, int timeout_ms) {
    for (int waited = 0; ; waited += 10) {
        int h = name_lookup(name);
        if (h >= 0 || h != -E_NOENT || waited >= timeout_ms) return h;
        sleep_ms(10);
    }
}

void storage_wait(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        int h = name_wait(argv[i], 15000);
        if (h >= 0) handle_close(h);
    }
}

int disk_register(int port) {
    for (int n = 0; n < 8; n++) {
        char name[8];
        snprintf(name, sizeof name, "disk%d", n);
        int r = name_register(name, port);
        if (r == 0) return n;
        if (r != -E_EXIST) return r;
    }
    return -E_NOMEM;
}

int storage_ready(const char *driver, int port) {
    char name[32];
    snprintf(name, sizeof name, "%s-hazir", driver);
    return name_register(name, port);
}

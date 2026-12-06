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

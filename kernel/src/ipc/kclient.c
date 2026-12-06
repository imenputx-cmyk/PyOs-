/* kclient.c - Cekirdek gorevlerinin (orn. cekirdek kabugu) servislerle konusmasi.
 * Kullanici programlarindaki userspace/lib/ipc.c ile ayni mantik. */
#include <ipc.h>
#include <string.h>
#include <pyos/names.h>
#include <pyos/syscalls.h>

/* Istek gonder, cevabi bekle. Her cagri icin gecici bir cevap portu acilir. */
int kipc_call(int h, struct ipc_msg *req, struct ipc_msg *resp) {
    struct handle_table *ht = &kernel_handles;
    int reply = ipc_port_create(ht);
    if (reply < 0) return reply;
    *resp = *req;
    int err = ipc_call(ht, h, resp, reply, 0);
    ipc_close(ht, reply);
    return err;
}

static void msg_init(struct ipc_msg *m, uint32_t type, const char *text) {
    memset(m, 0, sizeof *m);
    m->type = type;
    m->cap = m->reply = IPC_NO_HANDLE;
    if (text) {
        size_t n = strlen(text);
        if (n > IPC_DATA_MAX) n = IPC_DATA_MAX;
        memcpy(m->data, text, n);
        m->length = (uint32_t)n;
    }
}

int kname_lookup(const char *name) {
    struct ipc_msg req, resp;
    msg_init(&req, NAME_LOOKUP, name);
    int err = kipc_call(BOOTSTRAP_HANDLE, &req, &resp);
    if (err) return err;
    if (resp.arg[0] < 0) return (int)resp.arg[0];
    return resp.cap >= 0 ? resp.cap : -E_NOENT;
}

int kname_list(char *buf, int size) {
    struct ipc_msg req, resp;
    msg_init(&req, NAME_LIST, NULL);
    int err = kipc_call(BOOTSTRAP_HANDLE, &req, &resp);
    if (err) return err;
    int n = resp.length < (uint32_t)(size - 1) ? (int)resp.length : size - 1;
    memcpy(buf, resp.data, n);
    buf[n] = '\0';
    return n;
}

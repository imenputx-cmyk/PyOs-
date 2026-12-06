/* isimler - Isim sunucusu.
 *
 * Mikrocekirdekte servisler (suruculer, dosya sistemi...) birer programdir.
 * Bir program "klavye" servisine nasil ulasir? Isim sunucusuna sorar.
 * Her surec 0 numarali tutamakla dogar: isim sunucusuna gonderme hakki.
 * Bu program da ayni portun alma hakkina sahiptir. */
#include <pyos.h>

#define MAX_NAMES 64

struct entry { char name[NAME_MAX_LEN + 1]; int handle; };
static struct entry entries[MAX_NAMES];

static void get_name(const struct ipc_msg *m, char *out) {
    uint32_t n = m->length < NAME_MAX_LEN ? m->length : NAME_MAX_LEN;
    memcpy(out, m->data, n);
    out[n] = '\0';
}

static struct entry *find(const char *name) {
    for (int i = 0; i < MAX_NAMES; i++)
        if (entries[i].handle >= 0 && strcmp(entries[i].name, name) == 0) return &entries[i];
    return NULL;
}

/* Servisi kapanmis kayitlari temizle. */
static void prune(struct entry *e) {
    if (e && e->handle >= 0 && port_alive(e->handle) != 1) { handle_close(e->handle); e->handle = -1; }
}

int main(void) {
    for (int i = 0; i < MAX_NAMES; i++) entries[i].handle = -1;

    for (;;) {
        struct ipc_msg m, resp;
        if (port_recv(BOOTSTRAP_HANDLE, &m) < 0) continue;
        msg_init(&resp, m.type);
        char name[NAME_MAX_LEN + 1];

        switch (m.type) {
        case NAME_REGISTER: {
            for (int i = 0; i < MAX_NAMES; i++) prune(&entries[i]);   /* kapanmis servisleri temizle */
            get_name(&m, name);
            struct entry *e = find(name);
            prune(e);
            if (m.cap < 0 || !name[0])      { resp.arg[0] = -E_INVAL; }
            else if (e && e->handle >= 0)   { resp.arg[0] = -E_EXIST; handle_close(m.cap); }
            else {
                resp.arg[0] = -E_NOMEM;
                for (int i = 0; i < MAX_NAMES; i++) {
                    if (entries[i].handle >= 0) continue;
                    memcpy(entries[i].name, name, sizeof name);
                    entries[i].handle = m.cap;
                    resp.arg[0] = 0;
                    break;
                }
                if (resp.arg[0]) handle_close(m.cap);
            }
            break;
        }
        case NAME_LOOKUP: {
            get_name(&m, name);
            struct entry *e = find(name);
            prune(e);
            if (e && e->handle >= 0) { resp.cap = e->handle; resp.arg[0] = 0; }
            else resp.arg[0] = -E_NOENT;
            break;
        }
        case NAME_LIST: {
            size_t len = 0;
            for (int i = 0; i < MAX_NAMES; i++) {
                prune(&entries[i]);
                if (entries[i].handle < 0) continue;
                size_t n = strlen(entries[i].name);
                if (len + n + 1 > IPC_DATA_MAX) break;
                memcpy(resp.data + len, entries[i].name, n);
                len += n;
                resp.data[len++] = '\n';
            }
            if (len) len--;                 /* son satir sonunu at */
            resp.length = (uint32_t)len;
            break;
        }
        default:
            resp.arg[0] = -E_NOSYS;
        }
        if (m.reply >= 0) ipc_reply(&m, &resp);
        else if (m.cap >= 0 && m.type != NAME_REGISTER) handle_close(m.cap);
    }
}

/* klavye - PS/2 klavye surucusu (Turkce Q). Kullanici alaninda calisir!
 *
 * Mikrocekirdegin fikri: surucu siradan bir programdir.
 *  - Cekirdek bu programa sadece klavye portlarina (0x60-0x64) erisim izni verir.
 *  - Klavye kesmesi (IRQ 1) bu programin portuna mesaj olarak gelir.
 *  - Surucu cokerse sadece bu program kapanir; gozetmen onu yeniden baslatir.
 *
 * Istemciler "klavye" adiyla bulup KBD_READ istegi gonderir; tus gelince cevap alir. */
#include <pyos.h>
#include <pyos/keyboard.h>

/* Tarama kodu (scancode) -> Turkce Q karakteri */
static const uint16_t map_normal[128] = {
    [0x02] = '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '*', '-',
    [0x10] = 'q', 'w', 'e', 'r', 't', 'y', 'u', 0x131 /* ı */, 'o', 'p', 0x11F /* ğ */, 0xFC /* ü */,
    [0x1E] = 'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', 0x15F /* ş */, 'i', '"',
    [0x2B] = ',', 'z', 'x', 'c', 'v', 'b', 'n', 'm', 0xF6 /* ö */, 0xE7 /* ç */, '.',
    [0x37] = '*', [0x39] = ' ', [0x4A] = '-', [0x4E] = '+', [0x56] = '<',
    [0x47] = '7', '8', '9', [0x4B] = '4', '5', '6', [0x4F] = '1', '2', '3', '0', ',',
};

static const uint16_t map_shift[128] = {
    [0x02] = '!', '\'', '^', '+', '%', '&', '/', '(', ')', '=', '?', '_',
    [0x10] = 'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', 0x11E /* Ğ */, 0xDC /* Ü */,
    [0x1E] = 'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', 0x15E /* Ş */, 0x130 /* İ */, 0xE9 /* é */,
    [0x2B] = ';', 'Z', 'X', 'C', 'V', 'B', 'N', 'M', 0xD6 /* Ö */, 0xC7 /* Ç */, ':',
    [0x37] = '*', [0x39] = ' ', [0x4A] = '-', [0x4E] = '+', [0x56] = '>',
};

static const uint16_t map_altgr[128] = {
    [0x03] = 0xA3 /* £ */, '#', '$', 0xBD /* ½ */, [0x08] = '{', '[', ']', '}', '\\', '|',
    [0x10] = '@', [0x12] = 0x20AC /* € */, [0x1B] = '~', [0x2B] = '`', [0x56] = '|',
};

static const uint32_t map_special[128] = {
    [0x01] = KEY_ESCAPE, [0x0E] = KEY_BACKSPACE, [0x0F] = KEY_TAB, [0x1C] = KEY_ENTER,
    [0x3B] = KEY_F1, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6, KEY_F7, KEY_F8, KEY_F9, KEY_F10,
    [0x57] = KEY_F11, KEY_F12,
};

/* 0xE0 ile baslayan "genisletilmis" tuslar */
static const uint32_t map_extended[128] = {
    [0x1C] = KEY_ENTER, [0x35] = '/',
    [0x47] = KEY_HOME, KEY_UP, KEY_PAGE_UP, [0x4B] = KEY_LEFT, [0x4D] = KEY_RIGHT,
    [0x4F] = KEY_END, KEY_DOWN, KEY_PAGE_DOWN, KEY_INSERT, KEY_DELETE,
};

/* ---- Tus olaylari kuyrugu ---- */
struct key_event { uint32_t key; uint8_t mods; uint8_t pressed; };

#define QUEUE_SIZE 1024
static struct key_event queue[QUEUE_SIZE];
static uint32_t q_head, q_tail;

static void push(struct key_event ev) {
    uint32_t next = (q_head + 1) % QUEUE_SIZE;
    if (next != q_tail) { queue[q_head] = ev; q_head = next; }
}

/* ---- Tarama kodlarini cozme ---- */
static int     extended;
static uint8_t mods;
static int     caps_lock;

static int is_letter(uint16_t c) {
    return (c >= 'a' && c <= 'z') || c == 0x131 || c == 0x11F || c == 0xFC ||
           c == 0x15F || c == 0xF6 || c == 0xE7;
}

static void handle_scancode(uint8_t sc) {
    if (sc == 0xE0) { extended = 1; return; }
    int released = sc & 0x80;
    uint8_t code = sc & 0x7F;
    int ext = extended;
    extended = 0;

    uint8_t mod = 0;
    if (code == 0x2A || code == 0x36) mod = MOD_SHIFT;
    else if (code == 0x1D)            mod = MOD_CTRL;
    else if (code == 0x38)            mod = ext ? MOD_ALTGR : MOD_ALT;
    if (mod) {
        if (released) mods &= ~mod; else mods |= mod;
        return;
    }
    if (code == 0x3A) { if (!released) caps_lock = !caps_lock; return; }

    uint32_t key;
    if (ext)                    key = map_extended[code];
    else if (map_special[code]) key = map_special[code];
    else if (mods & MOD_ALTGR)  key = map_altgr[code];
    else {
        int shift = (mods & MOD_SHIFT) != 0;
        if (caps_lock && is_letter(map_normal[code])) shift = !shift;
        key = shift ? map_shift[code] : map_normal[code];
    }
    if (key) push((struct key_event){ key, mods, (uint8_t)!released });
}

/* ---- Bekleyen okuma istekleri ---- */
#define MAX_WAITERS 16
static struct ipc_msg waiters[MAX_WAITERS];
static int waiter_count;

static void answer(struct ipc_msg *req, struct key_event *ev) {
    struct ipc_msg resp;
    msg_init(&resp, KBD_READ);
    resp.arg[0] = ev->key;
    resp.arg[1] = ev->mods;
    resp.arg[2] = ev->pressed;
    ipc_reply(req, &resp);
}

static void serve_waiters(void) {
    while (waiter_count > 0 && q_tail != q_head) {
        struct key_event ev = queue[q_tail];
        q_tail = (q_tail + 1) % QUEUE_SIZE;
        answer(&waiters[0], &ev);
        for (int i = 1; i < waiter_count; i++) waiters[i - 1] = waiters[i];
        waiter_count--;
    }
}

static void read_hardware(void) {
    /* Durum yazmacinin 0. biti: okunacak bayt var. Bir kesme bildiriminde
     * birden fazla tus olabilir, hepsini oku. */
    while (io_in8(0x64) & 1) handle_scancode((uint8_t)io_in8(0x60));
}

int main(void) {
    int port = port_create();
    if (port < 0) { printf("klavye: port oluşturulamadı (%d)\n", port); return 1; }

    long err = io_in8(0x64);
    if (err < 0) { printf("klavye: G/Ç izni yok (%ld). Bu program sürücü olarak başlatılmalı.\n", err); return 1; }
    if ((err = irq_bind(1, port)) < 0) { printf("klavye: kesme bağlanamadı (%ld)\n", err); return 1; }
    read_hardware();                             /* bekleyen eski baytlari temizle */
    if ((err = name_register("klavye", port)) < 0) { printf("klavye: isim kaydı başarısız (%ld)\n", err); return 1; }

    for (;;) {
        struct ipc_msg m;
        if (port_recv(port, &m) < 0) continue;

        switch (m.type) {
        case IPC_TYPE_IRQ:
            read_hardware();
            break;
        case KBD_READ:
            if (waiter_count < MAX_WAITERS) waiters[waiter_count++] = m;
            else { struct ipc_msg r; msg_init(&r, KBD_READ); r.arg[0] = -E_AGAIN; ipc_reply(&m, &r); }
            break;
        case KBD_TEST_CRASH:
            printf("klavye: test için bilerek çöküyorum!\n");
            *(volatile int *)0 = 1;              /* gecersiz adres: cekirdek bu sureci kapatir */
            break;
        default:
            if (m.reply >= 0) handle_close(m.reply);
        }
        if (m.cap >= 0) handle_close(m.cap);
        serve_waiters();
    }
}

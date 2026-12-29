/* klavye - PS/2 klavye (Turkce Q) ve fare surucusu. Kullanici alaninda calisir!
 *
 * Mikrocekirdegin fikri: surucu siradan bir programdir.
 *  - Cekirdek bu programa sadece klavye portlarina (0x60-0x64) erisim izni verir.
 *  - Klavye kesmesi (IRQ 1) bu programin portuna mesaj olarak gelir.
 *  - Surucu cokerse sadece bu program kapanir; gozetmen onu yeniden baslatir.
 *
 * Istemciler "klavye" adiyla bulup KBD_READ istegi gonderir; tus gelince cevap alir.
 * Pencere sunucusu ise KBD_SUBSCRIBE ile kendi portunu verir: o andan itibaren
 * tum tus ve fare olaylari ona mesaj olarak gonderilir.
 *
 * Klavye ve fare ayni PS/2 denetleyicisini (8042) paylasir: 0x60 veri, 0x64
 * durum/komut. Durum yazmacinin 5. biti, gelen baytin fareden mi geldigini soyler. */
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

static bool send_event(struct ipc_msg *m);
static int  subscriber = -1;          /* pencere sunucusu: tum olaylar ona */
static int  intr_port = -1;           /* Ctrl+C haberi bekleyen kabuk */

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
    if (!key) return;
    /* Metin konsolunda program calisirken Ctrl+C: kabuga haber ver (programi o durdurur). */
    if (!released && (mods & MOD_CTRL) && !(mods & (MOD_ALT | MOD_ALTGR)) && (key == 'c' || key == 'C')
        && subscriber < 0 && intr_port >= 0) {
        struct ipc_msg im;
        msg_init(&im, KBD_INTR_EVENT);
        if (port_send_nb(intr_port, &im) == 0) return;
        handle_close(intr_port);
        intr_port = -1;
    }
    struct ipc_msg m;
    msg_init(&m, KBD_EVENT);
    m.arg[0] = key; m.arg[1] = mods; m.arg[2] = !released;
    if (!send_event(&m)) push((struct key_event){ key, mods, (uint8_t)!released });
}

/* ---- Bekleyen okuma istekleri ---- */
#define MAX_WAITERS 16
static struct ipc_msg waiters[MAX_WAITERS];
static int waiter_count;

static int answer(struct ipc_msg *req, struct key_event *ev) {
    struct ipc_msg resp;
    msg_init(&resp, KBD_READ);
    resp.arg[0] = ev->key;
    resp.arg[1] = ev->mods;
    resp.arg[2] = ev->pressed;
    return ipc_reply(req, &resp);
}

static void serve_waiters(void) {
    while (waiter_count > 0 && q_tail != q_head) {
        struct key_event ev = queue[q_tail];
        /* Bekleyen program durdurulduysa cevap gitmez: tus kaybolmasin, siradakine kalsin. */
        if (answer(&waiters[0], &ev) == 0) q_tail = (q_tail + 1) % QUEUE_SIZE;
        for (int i = 1; i < waiter_count; i++) waiters[i - 1] = waiters[i];
        waiter_count--;
    }
}

/* ---- Abone (pencere sunucusu) ---- */

static bool send_event(struct ipc_msg *m) {
    if (subscriber < 0) return false;
    int err = port_send_nb(subscriber, m);
    if (err == -E_PIPE || err == -E_BADF) {      /* abone gitti: eski duzene don */
        handle_close(subscriber);
        subscriber = -1;
        return false;
    }
    return true;                                 /* kuyruk doluysa olay duser */
}

/* ---- Fare ----
 * Fare 3 baytlik paketler gonderir (tekerlekliyse 4):
 *   0: dugmeler + isaret bitleri, 1: x hareketi, 2: y hareketi (yukari +), 3: tekerlek */
static bool    mouse_ok, mouse_wheel;
static uint8_t packet[4];
static int     packet_len;
static int     acc_dx, acc_dy, acc_wheel, last_buttons = -1;

static void mouse_flush(int buttons) {
    if (!acc_dx && !acc_dy && !acc_wheel && buttons == last_buttons) return;
    struct ipc_msg m;
    msg_init(&m, MOUSE_EVENT);
    m.arg[0] = acc_dx; m.arg[1] = acc_dy; m.arg[2] = buttons; m.arg[3] = acc_wheel;
    send_event(&m);
    acc_dx = acc_dy = acc_wheel = 0;
    last_buttons = buttons;
}

static void mouse_byte(uint8_t b) {
    if (packet_len == 0 && !(b & 0x08)) return;  /* ilk baytin 3. biti hep 1: senkron kaybi */
    packet[packet_len++] = b;
    if (packet_len < (mouse_wheel ? 4 : 3)) return;
    packet_len = 0;
    if (packet[0] & 0xC0) return;                 /* tasma: bu paketi at */
    int dx = packet[1] - ((packet[0] & 0x10) ? 256 : 0);
    int dy = packet[2] - ((packet[0] & 0x20) ? 256 : 0);
    int wheel = mouse_wheel ? (int8_t)packet[3] : 0;
    int buttons = packet[0] & 7;
    if (buttons != last_buttons && last_buttons >= 0) mouse_flush(last_buttons);  /* once hareket */
    acc_dx += dx; acc_dy -= dy; acc_wheel += wheel;
    if (buttons != last_buttons) mouse_flush(buttons);
}

static bool wait_input(void) {                   /* okunacak bayt gelene kadar (en fazla ~50 ms) */
    for (int i = 0; i < 50; i++) { if (io_in8(0x64) & 1) return true; sleep_ms(1); }
    return false;
}
static void wait_output(void) { for (int i = 0; i < 1000 && (io_in8(0x64) & 2); i++) { } }

static int mouse_cmd(uint8_t cmd) {
    wait_output(); io_out8(0x64, 0xD4);          /* "siradaki bayt fareye" */
    wait_output(); io_out8(0x60, cmd);
    return wait_input() ? (int)io_in8(0x60) : -1;  /* 0xFA = tamam */
}

static void drain(void) {                        /* bekleyen eski baytlari at */
    for (int i = 0; i < 64 && (io_in8(0x64) & 1); i++) { io_in8(0x60); sleep_ms(1); }
}

static void mouse_init(void) {
    /* Surucu yeniden baslarken denetleyicide eski bir tus kodu kalmis olabilir
     * (orn. Enter'in birakilmasi). Onu ayar baytı sanip yazarsak klavye kesmesi kapanir. */
    drain();
    wait_output(); io_out8(0x64, 0xA8);          /* fare kanalini ac */
    drain();
    wait_output(); io_out8(0x64, 0x20);          /* ayar baytini oku */
    if (!wait_input()) return;
    uint8_t cfg = (uint8_t)io_in8(0x60);
    cfg |= 0x01 | 0x02;                          /* klavye (IRQ 1) ve fare (IRQ 12) kesmeleri acik */
    cfg &= ~0x10;                                /* klavye saati acik */
    cfg &= ~0x20;                                /* fare saati acik */
    wait_output(); io_out8(0x64, 0x60);
    wait_output(); io_out8(0x60, cfg);
    if (mouse_cmd(0xF6) != 0xFA) return;         /* varsayilan ayarlar */
    /* Tekerlegi acmanin gizli yolu: ornekleme hizini 200, 100, 80 yap ve kimligi sor */
    mouse_cmd(0xF3); mouse_cmd(200); mouse_cmd(0xF3); mouse_cmd(100); mouse_cmd(0xF3); mouse_cmd(80);
    if (mouse_cmd(0xF2) == 0xFA && wait_input()) mouse_wheel = io_in8(0x60) == 3;
    mouse_ok = mouse_cmd(0xF4) == 0xFA;          /* hareketleri gondermeye basla */
}

static void read_hardware(void) {
    /* Durum yazmacinin 0. biti: okunacak bayt var. Bir kesme bildiriminde
     * birden fazla bayt olabilir, hepsini oku. 5. bit: bayt fareden. */
    long st;
    for (int guard = 0; guard < 256 && ((st = io_in8(0x64)) & 1); guard++) {
        uint8_t b = (uint8_t)io_in8(0x60);
        if (st & 0x20) mouse_byte(b); else handle_scancode(b);
    }
    if (last_buttons >= 0) mouse_flush(last_buttons);   /* biriken hareketi tek olayda gonder */
}

int main(void) {
    int port = port_create();
    if (port < 0) { printf("klavye: port oluşturulamadı (%d)\n", port); return 1; }

    long err = io_in8(0x64);
    if (err < 0) { printf("klavye: G/Ç izni yok (%ld). Bu program sürücü olarak başlatılmalı.\n", err); return 1; }
    /* Yeni bilgisayarlarin cogunda PS/2 denetleyicisi yoktur: durum yazmaci hep 0xFF okunur.
     * O zaman sadece USB klavye ve faresinden gelen girdiyi dagitiriz. */
    bool ps2 = err != 0xFF;
    if (ps2) {
        mouse_init();
        drain();                                 /* bekleyen eski baytlari temizle */
        last_buttons = -1;
        if ((err = irq_bind(1, port)) < 0) { printf("klavye: kesme bağlanamadı (%ld)\n", err); return 1; }
        if (mouse_ok && irq_bind(12, port) < 0) mouse_ok = false;
        read_hardware();
    }
    if ((err = name_register("klavye", port)) < 0) { printf("klavye: isim kaydı başarısız (%ld)\n", err); return 1; }
    if (mouse_ok) name_register("fare", port);
    else if (ps2) printf("klavye: fare bulunamadı\n");
    else printf("klavye: PS/2 denetleyicisi yok (USB klavye kullanılabilir)\n");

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
        case KBD_SUBSCRIBE: {
            if (subscriber >= 0) handle_close(subscriber);
            subscriber = m.cap;
            m.cap = -1;                          /* tutamagi sakliyoruz, kapatma */
            struct ipc_msg r; msg_init(&r, KBD_SUBSCRIBE);
            r.arg[0] = 0; r.arg[1] = mouse_ok; r.arg[2] = mouse_wheel;
            ipc_reply(&m, &r);
            break;
        }
        case KBD_INTR: {
            if (intr_port >= 0) handle_close(intr_port);
            intr_port = m.cap;
            m.cap = -1;
            struct ipc_msg r; msg_init(&r, KBD_INTR);
            ipc_reply(&m, &r);
            break;
        }
        /* USB surucusunden gelen girdi: tuslar PS/2 tarama kodu olarak gelir, ayni yoldan gecer */
        case KBD_INJECT_SCANCODES:
            for (int i = 0; i < (int)m.arg[1] && i < 8; i++) handle_scancode((uint8_t)(m.arg[0] >> (8 * i)));
            break;
        case KBD_INJECT_MOUSE:
        case KBD_INJECT_TABLET: {
            struct ipc_msg e;
            msg_init(&e, m.type == KBD_INJECT_MOUSE ? MOUSE_EVENT : MOUSE_ABS_EVENT);
            for (int i = 0; i < 4; i++) e.arg[i] = m.arg[i];
            send_event(&e);
            break;
        }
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

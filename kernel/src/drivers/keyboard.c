#include <keyboard.h>
#include <interrupts.h>
#include <spinlock.h>
#include <io.h>
#include <sched.h>

/* Klavye her tusa basildiginda/birakildiginda "tarama kodu" (scancode) gonderir.
 * Bu tablolar tarama kodunu Turkce Q klavyedeki karaktere cevirir. */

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

/* ---- Olay kuyrugu: kesme isleyicisi yazar, cekirdek okur ---- */
#define QUEUE_SIZE 1024              /* ~500 tus: kullanici onceden yazabilsin */
static struct key_event queue[QUEUE_SIZE];
static uint32_t q_head, q_tail;
static spinlock_t q_lock = SPINLOCK_INIT;
static struct thread *waiter;                 /* tus bekleyen gorev */

static void push(struct key_event ev) {
    spin_lock(&q_lock);                       /* kesme icindeyiz: kesmeler zaten kapali */
    uint32_t next = (q_head + 1) % QUEUE_SIZE;
    if (next != q_tail) { queue[q_head] = ev; q_head = next; }   /* doluysa tusu at */
    struct thread *w = waiter;
    waiter = NULL;
    spin_unlock(&q_lock);
    if (w) thread_unblock(w);                 /* bekleyeni uyandir */
}

void keyboard_wait(struct key_event *ev) {
    for (;;) {
        spin_lock_irqsave(&q_lock);
        if (q_tail != q_head) {
            *ev = queue[q_tail];
            q_tail = (q_tail + 1) % QUEUE_SIZE;
            spin_unlock_irqrestore(&q_lock);
            return;
        }
        /* Kuyruk bos: kendimizi "bekliyor" yapip siramizi birakiyoruz. Kilit
         * tutulurken isaretledigimiz icin araya giren tus kaybolmaz. */
        waiter = thread_current();
        thread_prepare_block();
        spin_unlock_irqrestore(&q_lock);
        thread_yield();
    }
}

bool keyboard_read(struct key_event *ev) {
    spin_lock_irqsave(&q_lock);
    bool have = q_tail != q_head;
    if (have) { *ev = queue[q_tail]; q_tail = (q_tail + 1) % QUEUE_SIZE; }
    spin_unlock_irqrestore(&q_lock);
    return have;
}

/* ---- Tarama kodlarini cozme ---- */
static bool    extended;          /* son bayt 0xE0 miydi? */
static uint8_t mods;
static bool    caps_lock;

static bool is_letter(uint16_t c) {
    return (c >= 'a' && c <= 'z') || c == 0x131 || c == 0x11F || c == 0xFC ||
           c == 0x15F || c == 0xF6 || c == 0xE7;
}

static void handle_scancode(uint8_t sc) {
    if (sc == 0xE0) { extended = true; return; }
    bool released = sc & 0x80;
    uint8_t code = sc & 0x7F;
    bool ext = extended;
    extended = false;

    /* Degistirici tuslar */
    uint8_t mod = 0;
    if (code == 0x2A || code == 0x36) mod = MOD_SHIFT;
    else if (code == 0x1D)            mod = MOD_CTRL;
    else if (code == 0x38)            mod = ext ? MOD_ALTGR : MOD_ALT;
    if (mod) {
        if (released) mods &= ~mod; else mods |= mod;
        return;
    }
    if (code == 0x3A) { if (!released) caps_lock = !caps_lock; return; }

    uint32_t key = 0;
    if (ext) {
        key = map_extended[code];
    } else if (map_special[code]) {
        key = map_special[code];
    } else if (mods & MOD_ALTGR) {
        key = map_altgr[code];
    } else {
        bool shift = mods & MOD_SHIFT;
        if (caps_lock && is_letter(map_normal[code])) shift = !shift;
        key = shift ? map_shift[code] : map_normal[code];
    }
    if (!key) return;
    push((struct key_event){ .key = key, .mods = mods, .pressed = !released });
}

static struct regs *on_irq(struct regs *r) {
    handle_scancode(inb(0x60));
    return r;
}

void keyboard_init(void) {
    while (inb(0x64) & 1) inb(0x60);   /* bekleyen eski baytlari temizle */
    irq_register(1, on_irq);
}

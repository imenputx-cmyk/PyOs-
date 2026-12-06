/* keyboard.h - PS/2 klavye surucusu (Turkce Q duzeni). */
#pragma once
#include <stdint.h>
#include <stdbool.h>

/* Ozel tuslar: Unicode araliginin disindaki numaralar */
#define KEY_ENTER     '\n'
#define KEY_BACKSPACE '\b'
#define KEY_TAB       '\t'
#define KEY_ESCAPE    0x1B
#define KEY_SPECIAL   0x110000
enum {
    KEY_UP = KEY_SPECIAL, KEY_DOWN, KEY_LEFT, KEY_RIGHT,
    KEY_HOME, KEY_END, KEY_PAGE_UP, KEY_PAGE_DOWN, KEY_INSERT, KEY_DELETE,
    KEY_F1, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6,
    KEY_F7, KEY_F8, KEY_F9, KEY_F10, KEY_F11, KEY_F12,
};

/* Degistirici tuslar */
#define MOD_SHIFT 1
#define MOD_CTRL  2
#define MOD_ALT   4
#define MOD_ALTGR 8

struct key_event {
    uint32_t key;        /* Unicode karakter ya da KEY_* */
    uint8_t  mods;
    bool     pressed;
};

void keyboard_init(void);
bool keyboard_read(struct key_event *ev);   /* olay yoksa false */
void keyboard_wait(struct key_event *ev);   /* tus gelene kadar gorevi uyutur */

/* pyos/keyboard.h - Klavye tus kodlari ve klavye surucusu (klavye) protokolu. */
#pragma once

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

/* Protokol */
#define KBD_READ        1   /* siradaki tus olayi -> arg[0]=tus, arg[1]=degistiriciler, arg[2]=basildi mi */
#define KBD_TEST_CRASH  99  /* test: surucu bilerek coker (gozetmen yeniden baslatir) */

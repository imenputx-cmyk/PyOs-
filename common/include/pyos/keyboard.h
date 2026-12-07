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
#define KBD_SUBSCRIBE   2   /* cap = port: bundan sonra tum tus ve fare olaylari bu porta gonderilir */
#define KBD_INTR        3   /* cap = port: Ctrl+C tus olarak degil KBD_INTR_EVENT olarak bu porta gider (cap yok: birak) */
#define KBD_INTR_EVENT 0x1005  /* (surucu -> kabuk) Ctrl+C basildi (CON_INTR_EVENT ile ayni) */
/* Surucunun aboneye gonderdigi olaylar: baska protokollerle karismasin diye yuksek numaralar
 * (abone, yani pencere sunucusu, ayni porttan uygulama isteklerini de alir). */
#define KBD_EVENT  0x1003   /* (surucu -> abone) arg[0]=tus, arg[1]=degistiriciler, arg[2]=basildi mi */
#define MOUSE_EVENT 0x1004  /* (surucu -> abone) arg[0]=dx, arg[1]=dy (asagi +), arg[2]=dugmeler, arg[3]=tekerlek */

/* Fare dugmeleri */
#define MOUSE_LEFT   1
#define MOUSE_RIGHT  2
#define MOUSE_MIDDLE 4
#define KBD_TEST_CRASH  99  /* test: surucu bilerek coker (gozetmen yeniden baslatir) */

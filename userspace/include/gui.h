/* gui.h - Pencereli uygulamalar icin kolay arayuz.
 *
 *   gui_init();
 *   struct gui_window *w = gui_open("Merhaba", 400, 300, 0);
 *   gfx_fill(&w->c, 0, 0, w->w, w->h, TH_BG);          // pencerenin tuvaline ciz
 *   gfx_text(&w->c, 20, 20, "Merhaba!", TH_TEXT);
 *   gui_flush(w);                                      // ekranda goster
 *   struct gui_event ev;
 *   while (gui_wait(&ev) == 0) {
 *       if (ev.type == GUI_EV_CLOSE) break;
 *       ...
 *   }
 */
#pragma once
#include <pyos.h>
#include <gfx.h>
#include <pyos/gui.h>
#include <pyos/keyboard.h>

struct gui_window {
    int           id, w, h;
    struct canvas c;           /* pencerenin icerigi: buraya cizin */
    bool          focused;
    int           memh;        /* paylasilan bellek tutamagi */
    uint32_t     *px;
};

#define GUI_EV_TIMER 0x200     /* gui_timer ile kurulan sure doldu */
#define GUI_EV_OTHER 0x201     /* baska bir mesaj (ev.msg): uygulama kendisi isler */

struct gui_event {
    int                type;         /* GUI_EV_... */
    struct gui_window *win;
    /* GUI_EV_KEY */
    uint32_t key;
    int      mods;
    bool     pressed;
    /* GUI_EV_MOUSE */
    int x, y, buttons, kind, clicks, wheel;
    /* GUI_EV_RESIZE: istenen boyut */
    int w, h;
    /* GUI_EV_FOCUS */
    bool focus;
    struct ipc_msg msg;          /* ham mesaj (GUI_EV_OTHER icin) */
};

int  gui_init(void);                                  /* 0 ya da -hata */
int  gui_port(void);                                  /* olay portu (baska mesajlar da buraya gelebilir) */
void gui_screen(int *w, int *h);                      /* ekran boyutu (gorev cubugu haric) */
struct gui_window *gui_open(const char *title, int w, int h, int flags);   /* flags: GUI_RESIZABLE */
void gui_close(struct gui_window *win);
void gui_title(struct gui_window *win, const char *title);
void gui_update(struct gui_window *win, int x, int y, int w, int h);   /* bu kismi ekrana yansit */
void gui_flush(struct gui_window *win);                                /* tamamini */
int  gui_resize(struct gui_window *win, int w, int h);                 /* yeni tuval (icerik silinir) */
int  gui_wait(struct gui_event *ev);                  /* olay gelene kadar bekle */
int  gui_poll(struct gui_event *ev);                  /* olay yoksa hemen -E_AGAIN */
void gui_timer(int ms, int period_ms);                /* ms sonra (sonra her period_ms'de) GUI_EV_TIMER */

/* Pano (kopyala / yapistir): tum uygulamalar ortak kullanir */
int   gui_clip_set(const char *text, size_t len);    /* 0 ya da -hata */
char *gui_clip_get(size_t *len);                      /* malloc'lu, sonu '\0'; bossa NULL (free edin) */

/* Ekran cozunurlugu (pencere sunucusu ayarlar ve diske kaydeder).
 * gui_set_mode(0, 0): kart destekliyor mu (0 ya da -E_NOSYS). */
int   gui_set_mode(int w, int h);

/* Kucuk yardimcilar */
void gui_button(struct canvas *c, struct rect r, const char *label, bool hover, bool primary);
bool gui_ctrl(const struct gui_event *ev, char letter);   /* Ctrl+harf basildi mi */

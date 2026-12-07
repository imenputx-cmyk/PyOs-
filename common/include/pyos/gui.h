/* pyos/gui.h - Pencere sunucusu ("pencere") protokolu.
 *
 * Pencere sunucusu ekranin sahibidir. Her uygulama:
 *   1) GUI_CONNECT ile kendi olay portunu verir (tus, fare, kapatma olaylari buraya gelir),
 *   2) bir bellek nesnesi olusturur (genislik x yukseklik x 4 bayt) ve GUI_CREATE ile
 *      pencere acar. Pencerenin icerigi bu paylasilan bellektir: uygulama piksellerini
 *      oraya cizer, sonra GUI_UPDATE ile "su dikdortgen degisti" der.
 * Sunucu pencerenin cercevesini, baslik cubugunu, gorev cubugunu ve fare imlecini
 * kendisi cizer ve hepsini birlestirip (compositing) ekrana kopyalar.
 *
 * Bu dosyayi dogrudan kullanmayin: userspace/include/gui.h daha kolay fonksiyonlar sunar. */
#pragma once
#include <stdint.h>

/* Istekler (uygulama -> sunucu) */
#define GUI_CONNECT   1   /* cap = olay portu                                                */
#define GUI_CREATE    2   /* cap = piksel bellegi, arg0 = gen., arg1 = yuk., arg2 = bayraklar, data = baslik -> arg0 = no */
#define GUI_UPDATE    3   /* arg0 = no, arg1 = x, arg2 = y, arg3 = gen | yuk << 32 (cevapsiz)    */
#define GUI_TITLE     4   /* arg0 = no, data = baslik                                        */
#define GUI_DESTROY   5   /* arg0 = no                                                       */
#define GUI_SCREEN    6   /* -> arg0 = ekran gen., arg1 = kullanilabilir yukseklik           */
#define GUI_RESIZE    7   /* cap = yeni bellek, arg0 = no, arg1 = gen., arg2 = yuk.            */
#define GUI_FOCUS     8   /* arg0 = no: pencereyi one getir                                  */
#define GUI_CLIP_SET  9   /* pano: cap = bellek nesnesi (metin), arg0 = bayt (0 = bosalt)     */
#define GUI_CLIP_GET 10   /* pano: cap = bellek nesnesi (yoksa sadece boyut) -> arg0 = bayt  */
#define GUI_CLIP_MAX (1024 * 1024)
#define GUI_SET_MODE 11   /* ekran cozunurlugu: arg0 = gen., arg1 = yuk. (0, 0: sadece destekleniyor mu) */

/* GUI_CREATE bayraklari */
#define GUI_RESIZABLE 1   /* uygulama GUI_EV_RESIZE'i destekler: buyutme dugmesi ve kose tutamagi */

/* Olaylar (sunucu -> uygulamanin olay portu) */
#define GUI_EV_KEY    0x100  /* arg0 = no, arg1 = tus, arg2 = degistiriciler, arg3 = basildi mi */
#define GUI_EV_MOUSE  0x101  /* arg0 = no, arg1 = x, arg2 = y, arg3 = GUI_MOUSE_PACK(...)       */
#define GUI_EV_CLOSE  0x102  /* arg0 = no: kapatma dugmesine basildi                           */
#define GUI_EV_FOCUS  0x103  /* arg0 = no, arg1 = 1 odak geldi / 0 gitti                        */
#define GUI_EV_RESIZE 0x104  /* arg0 = no, arg1 = istenen gen., arg2 = istenen yuk. (buyut/kucult) */

/* Fare olayi turleri */
#define GUI_MOUSE_MOVE  0
#define GUI_MOUSE_DOWN  1
#define GUI_MOUSE_UP    2
#define GUI_MOUSE_WHEEL 3
#define GUI_MOUSE_LEAVE 4    /* imlec pencereden cikti */

/* arg3 = dugmeler | tur << 8 | tiklama sayisi << 16 | (tekerlek & 0xFF) << 24 */
#define GUI_MOUSE_PACK(buttons, kind, clicks, wheel) \
    ((int64_t)(((uint32_t)(buttons) & 0xFF) | ((uint32_t)(kind) << 8) | ((uint32_t)(clicks) << 16) | (((uint32_t)(wheel) & 0xFF) << 24)))

#define GUI_TITLE_H  28      /* baslik cubugu yuksekligi */
#define GUI_TASKBAR_H 40     /* gorev cubugu yuksekligi */
#define GUI_MAX_W    4096
#define GUI_MAX_H    4096

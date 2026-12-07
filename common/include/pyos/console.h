/* pyos/console.h - Terminal (konsol) protokolu.
 *
 * Grafik terminal bir sunucu gibi calisir: kendi icinde baslattigi kabuga
 * "KONSOL=<ad>" ortam degiskenini verir. Kutuphane (userspace/lib/file.c) bu
 * degiskeni gorurse ekrana yazilanlari (fd 1 ve 2) ve klavye okumalarini
 * cekirdek konsolu yerine o terminale gonderir. Kabugun baslattigi programlar
 * ortami miras alir; onlarin ciktisi da ayni pencereye gider. */
#pragma once

#define CON_WRITE     1   /* data = metin (UTF-8, ANSI renk kodlari olabilir), length = bayt */
#define CON_READ_KEY  2   /* -> arg0 = tus, arg1 = degistiriciler (tus gelene kadar cevap gelmez) */
#define CON_SIZE      3   /* -> arg0 = sutun, arg1 = satir */
#define CON_INTR      4   /* cap = port: Ctrl+C basilinca tus yerine bu porta CON_INTR_EVENT gelir.
                           * cap yok: birak. (Kabuk program calistirirken kullanir.) */
#define CON_INTR_EVENT 0x1005   /* (konsol -> kabuk) Ctrl+C basildi */

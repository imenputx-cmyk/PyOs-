/* pyos/block.h - Blok aygiti (disk) protokolu.
 *
 * Disk surucusu "disk0", "disk1"... adlariyla kaydolur. Veri mesajla degil,
 * paylasilan bellekle tasinir: istemci bir bellek nesnesi olusturur ve
 * BLK_ATTACH ile surucuye verir. Surucu diskten okudugunu dogrudan oraya
 * yazar (DMA), istemci de yazilacak veriyi oraya koyar. */
#pragma once

#define BLK_INFO    1    /* -> arg0 = sektor sayisi, arg1 = sektor boyutu, data = model adi */
#define BLK_ATTACH  2    /* cap = bellek nesnesi (paylasilan tampon) */
#define BLK_READ    3    /* arg0 = LBA, arg1 = sektor sayisi, arg2 = tampondaki konum */
#define BLK_WRITE   4    /* ayni */
#define BLK_FLUSH   5    /* diskin onbellegini kalici hale getir */

/* Cevaplarda arg0 >= 0 basari, < 0 hata kodu (ornegin -E_IO) */
#define BLK_MAX_SECTORS 128   /* bir istekte en fazla (64 KiB) */

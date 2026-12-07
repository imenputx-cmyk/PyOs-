/* pyos/sound.h - Ses surucusu ("ses") protokolu.
 *
 * Ayni anda en fazla 4 program ses calabilir; surucu hepsini karistirir. Her
 * program kendi ornekleme hizini kullanabilir (4000-192000 Hz): surucu sesi
 * kartin hizina (48 kHz) cevirir. Program bir paylasilan tampon verir
 * (SND_ATTACH), ses bicimini bildirir (SND_OPEN), sonra tamponun basina koydugu
 * ornekleri SND_WRITE ile gonderir. SND_WRITE, veri surucunun halkasina sigana
 * kadar cevap vermez: program boylece kendiliginden calma hizinda ilerler.
 *
 * Ornekler: isaretli 16 bit ya da isaretsiz 8 bit, 1 ya da 2 kanal (sol, sag
 * sirayla), WAV dosyalarindaki gibi. Surucu hepsini 16 bit stereo'ya cevirir. */
#pragma once

#define SND_INFO    1   /* -> data = ses kartinin / kodegin adi, arg1 = ses duzeyi,
                           arg2 = su an acik akis sayisi                                  */
#define SND_ATTACH  2   /* cap = paylasilan tampon (en fazla SND_BUF_SIZE kullanilir)
                           -> 0 ya da -E_BUSY (zaten 4 program ses caliyor)               */
#define SND_OPEN    3   /* arg0 = ornekleme hizi (Hz), arg1 = kanal (1, 2), arg2 = bit (8, 16)
                           -> 0 ya da -E_INVAL                                            */
#define SND_WRITE   4   /* arg0 = bayt (tamponun basindan, tam ornek) -> kabul edilen bayt */
#define SND_DRAIN   5   /* verilen her sey calinana kadar bekle                           */
#define SND_CLOSE   6   /* hemen sustur ve birak                                          */
#define SND_VOLUME  7   /* arg0 = ses duzeyi 0..100 (-1: degistirme) -> simdiki duzey      */

#define SND_BUF_SIZE (64 * 1024)

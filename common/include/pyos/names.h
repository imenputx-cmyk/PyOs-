/* pyos/names.h - Isim sunucusu (isimler) protokolu.
 * Servisler adlarini kaydeder; istemciler adla arayip porta tutamak alir. */
#pragma once

#define NAME_REGISTER 1   /* data = ad, cap = servisin portu        -> arg[0] = 0 / -hata */
#define NAME_LOOKUP   2   /* data = ad                               -> cap = port, arg[0] = 0 / -E_NOENT */
#define NAME_LIST     3   /*                                         -> data = "ad\nad\n..." */

#define NAME_MAX_LEN  32

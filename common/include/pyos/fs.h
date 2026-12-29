/* pyos/fs.h - Dosya sunucusu protokolu.
 *
 * "dosya" servisi diskteki FAT32 dosya sistemini yonetir. Programlar bu
 * dosyayi dogrudan kullanmaz: userspace/lib/file.c icindeki open(), read(),
 * write()... fonksiyonlari bu mesajlari gonderir.
 *
 * Her istemci once FS_ATTACH ile bir paylasilan tampon verir. Yollar ve
 * okunan/yazilan veri bu tamponun basindan itibaren tasinir. */
#pragma once
#include <stdint.h>

#define FS_BUFFER_SIZE (64 * 1024)
#define FS_PATH_MAX    1024
#define FS_NAME_MAX    240

#define FS_ATTACH   1    /* cap = paylasilan tampon */
#define FS_OPEN     2    /* tampon: yol. arg0 = bayraklar -> arg0 = dosya no, arg1 = boyut, arg2 = ozellik */
#define FS_CLOSE    3    /* arg0 = dosya no */
#define FS_READ     4    /* arg0 = no, arg1 = konum, arg2 = uzunluk -> arg0 = okunan (tamponda) */
#define FS_WRITE    5    /* arg0 = no, arg1 = konum, arg2 = uzunluk (tamponda) -> arg0 = yazilan */
#define FS_STAT     6    /* tampon: yol -> arg1 = boyut, arg2 = ozellik, arg3 = degisme zamani */
#define FS_READDIR  7    /* arg0 = klasorun dosya nosu, arg1 = sira -> arg0 = adet, arg1 = yeni sira; tampon: fs_dirent[] */
#define FS_MKDIR    8    /* tampon: yol */
#define FS_UNLINK   9    /* tampon: yol (dosya ya da bos klasor) */
#define FS_RENAME  10    /* tampon: "eski\0yeni\0" */
#define FS_SYNC    11    /* her seyi diske yaz */
#define FS_STATFS  12    /* -> arg0 = kume boyutu, arg1 = toplam kume, arg2 = bos kume; data = etiket */
#define FS_TRUNCATE 13   /* arg0 = no, arg1 = yeni boyut */
#define FS_FSTAT   14    /* arg0 = no -> arg1 = boyut, arg2 = ozellik, arg3 = degisme zamani */
#define FS_UNMOUNT 15    /* her seyi diske yaz ve diski birak (guvenle cikarma); kok disk icin -E_BUSY */

/* Acma bayraklari (POSIX ile ayni degerler) */
#define O_RDONLY    0x0000
#define O_WRONLY    0x0001
#define O_RDWR      0x0002
#define O_ACCMODE   0x0003
#define O_CREAT     0x0040
#define O_EXCL      0x0080
#define O_TRUNC     0x0200
#define O_APPEND    0x0400
#define O_DIRECTORY 0x10000

/* Ozellikler */
#define FS_ATTR_DIR      1
#define FS_ATTR_READONLY 2

struct fs_dirent {
    uint64_t size;
    uint32_t attr;
    uint32_t reserved;
    int64_t  mtime;              /* Unix zamani */
    char     name[FS_NAME_MAX];  /* UTF-8 */
};

/* arch/cc.h - lwIP'in PyOs'a uyarlanmasi: derleyici ve platform ayarlari. */
#pragma once
#include <stdint.h>
#include <stddef.h>

#define BYTE_ORDER LITTLE_ENDIAN

/* Standart C kutuphanesinde olup bizde olmayan basliklar: lwIP kendisininkini kullansin */
#define LWIP_NO_INTTYPES_H 1
#define LWIP_NO_CTYPE_H    1
#define LWIP_NO_UNISTD_H   1
typedef long ssize_t;           /* limits.h SSIZE_MAX tanimliyor, unistd.h ise yok */
#define X8_F  "02x"
#define U16_F "u"
#define S16_F "d"
#define X16_F "x"
#define U32_F "u"
#define S32_F "d"
#define X32_F "x"
#define SZT_F "lu"

int  printf(const char *fmt, ...);
void _exit_with(int code) __attribute__((noreturn));
uint32_t pyos_lwip_rand(void);

#define LWIP_PLATFORM_DIAG(x)   do { printf x; } while (0)
#define LWIP_PLATFORM_ASSERT(x) do { printf("ag: lwIP hatası: %s (%s:%d)\n", x, __FILE__, __LINE__); _exit_with(3); } while (0)
#define LWIP_RAND()             pyos_lwip_rand()

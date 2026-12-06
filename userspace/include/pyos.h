/* pyos.h - PyOs ++ kullanici programlari icin kucuk kutuphane.
 * Sistem cagrilarini C fonksiyonlari olarak sunar. 5. asamada yerini
 * POSIX uyumlu bir C kutuphanesine (libc) birakacak. */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <string.h>
#include <format.h>
#include <pyos/syscalls.h>

static inline long syscall3(long n, long a1, long a2, long a3) {
    long ret;
    __asm__ volatile ("int $0x80" : "=a"(ret) : "a"(n), "D"(a1), "S"(a2), "d"(a3) : "memory");
    return ret;
}

static inline long write(int fd, const void *buf, size_t len) { return syscall3(SYS_WRITE, fd, (long)buf, (long)len); }
static inline void yield(void)              { syscall3(SYS_YIELD, 0, 0, 0); }
static inline void sleep_ms(uint64_t ms)    { syscall3(SYS_SLEEP_MS, (long)ms, 0, 0); }
static inline long getpid(void)             { return syscall3(SYS_GETPID, 0, 0, 0); }
static inline long uptime_ms(void)          { return syscall3(SYS_UPTIME_MS, 0, 0, 0); }
static inline long cpu_id(void)             { return syscall3(SYS_CPU_ID, 0, 0, 0); }
__attribute__((noreturn)) static inline void exit(int code) {
    syscall3(SYS_EXIT, code, 0, 0);
    __builtin_unreachable();
}

int printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int puts(const char *s);

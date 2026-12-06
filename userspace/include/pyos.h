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
#include <pyos/ipc.h>
#include <pyos/names.h>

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

/* ---- Mesajlasma (IPC) ---- */
static inline int  port_create(void)                  { return (int)syscall3(SYS_PORT_CREATE, 0, 0, 0); }
static inline int  port_send(int h, const struct ipc_msg *m) { return (int)syscall3(SYS_PORT_SEND, h, (long)m, 0); }
static inline int  port_recv(int h, struct ipc_msg *m)       { return (int)syscall3(SYS_PORT_RECV, h, (long)m, 0); }
static inline int  port_call(int h, struct ipc_msg *m, int reply_h) { return (int)syscall3(SYS_PORT_CALL, h, (long)m, reply_h); }
/* Sunucular icin: m'yi reply_h'ye cevap olarak gonder, sonra recv_h'den siradakini m'ye al. */
static inline int  port_reply_wait(int reply_h, struct ipc_msg *m, int recv_h) {
    return (int)syscall3(SYS_PORT_REPLY_WAIT, reply_h, (long)m, recv_h);
}
static inline int  handle_close(int h)                { return (int)syscall3(SYS_HANDLE_CLOSE, h, 0, 0); }
static inline int  port_alive(int h)                  { return (int)syscall3(SYS_PORT_ALIVE, h, 0, 0); }
static inline long spawn(const char *name)            { return syscall3(SYS_SPAWN, (long)name, (long)strlen(name), 0); }
static inline long wait_pid(long pid)                 { return syscall3(SYS_WAIT, pid, 0, 0); }

/* ---- Donanim erisimi (sadece izin verilen suruculer) ---- */
static inline int  irq_bind(int irq, int h)           { return (int)syscall3(SYS_IRQ_BIND, irq, h, 0); }
static inline long io_in8(uint16_t port)              { return syscall3(SYS_IO_IN, port, 1, 0); }
static inline long io_out8(uint16_t port, uint8_t v)  { return syscall3(SYS_IO_OUT, port, 1, v); }

/* ipc.c */
void msg_init(struct ipc_msg *m, uint32_t type);
void msg_set_text(struct ipc_msg *m, const char *text);
int  ipc_call(int h, struct ipc_msg *req, struct ipc_msg *resp);  /* istek gonder, cevap bekle */
int  ipc_reply(struct ipc_msg *req, struct ipc_msg *resp);        /* istegin cevap portuna gonder ve kapat */
int  name_register(const char *name, int port);
int  name_lookup(const char *name);                               /* tutamak ya da -hata */
int  name_wait(const char *name, int timeout_ms);                 /* kaydolana kadar bekle */

int printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int puts(const char *s);

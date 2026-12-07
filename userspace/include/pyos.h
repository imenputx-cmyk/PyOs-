/* pyos.h - PyOs ++ kullanici programlari icin kucuk kutuphane.
 * Sistem cagrilarini C fonksiyonlari olarak sunar. 5. asamada yerini
 * POSIX uyumlu bir C kutuphanesine (libc) birakacak. */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <format.h>
#include <pyos/syscalls.h>
#include <pyos/ipc.h>
#include <pyos/names.h>
#include <pyos/pci.h>
#include <pyos/fs.h>
#include <pyos/net.h>
#include <utf8.h>

static inline long syscall3(long n, long a1, long a2, long a3) {
    long ret;
    __asm__ volatile ("int $0x80" : "=a"(ret) : "a"(n), "D"(a1), "S"(a2), "d"(a3) : "memory");
    return ret;
}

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
/* Beklemeden: kuyruk doluysa / mesaj yoksa hemen -E_AGAIN */
static inline int  port_send_nb(int h, const struct ipc_msg *m) { return (int)syscall3(SYS_PORT_SEND, h, (long)m, IPC_NONBLOCK); }
static inline int  port_recv_nb(int h, struct ipc_msg *m)       { return (int)syscall3(SYS_PORT_RECV, h, (long)m, IPC_NONBLOCK); }
/* ms sonra (period > 0 ise her period ms'de bir) porta IPC_TYPE_TIMER mesaji. ms = 0: iptal */
static inline int  timer_set(int h, uint64_t ms, uint64_t period) { return (int)syscall3(SYS_TIMER, h, (long)ms, (long)period); }
static inline int  fb_info(struct fb_info *out)       { return (int)syscall3(SYS_FB_INFO, (long)out, 0, 0); }
static inline void *fb_map(void)                      { return (void *)syscall3(SYS_FB_MAP, 0, 0, 0); }
static inline int  fb_mode(int w, int h)              { return (int)syscall3(SYS_FB_MODE, w, h, 0); }
static inline int  port_call(int h, struct ipc_msg *m, int reply_h) { return (int)syscall3(SYS_PORT_CALL, h, (long)m, reply_h); }
/* Sunucular icin: m'yi reply_h'ye cevap olarak gonder, sonra recv_h'den siradakini m'ye al. */
static inline int  port_reply_wait(int reply_h, struct ipc_msg *m, int recv_h) {
    return (int)syscall3(SYS_PORT_REPLY_WAIT, reply_h, (long)m, recv_h);
}
static inline int  handle_close(int h)                { return (int)syscall3(SYS_HANDLE_CLOSE, h, 0, 0); }
static inline int  port_alive(int h)                  { return (int)syscall3(SYS_PORT_ALIVE, h, 0, 0); }
static inline long spawn(const char *name)            { return syscall3(SYS_SPAWN, (long)name, (long)strlen(name), 0); }
static inline long wait_pid(long pid)                 { return syscall3(SYS_WAIT, pid, 0, 0); }
static inline int  proc_alive(long pid)               { return (int)syscall3(SYS_PROC_ALIVE, pid, 0, 0); }
/* Sureci (ve alt sureclerini) durdur: sadece kendi baslattiklarin. Cikis kodu EXIT_KILLED. */
static inline int  kill(long pid)                     { return (int)syscall3(SYS_KILL, pid, 0, 0); }
static inline long time_now(void)                     { return syscall3(SYS_TIME, 0, 0, 0); }
static inline long spawn_elf(const struct spawn_req *r) { return syscall3(SYS_SPAWN_ELF, (long)r, 0, 0); }

/* ---- Paylasilan bellek ---- */
static inline int   mem_create(size_t bytes, int flags) { return (int)syscall3(SYS_MEM_CREATE, (long)bytes, flags, 0); }
/* Basarisizsa negatif hata kodunu isaretci olarak dondurur: (long)p < 0 ile kontrol et. */
static inline void *mem_map(int h)                     { return (void *)syscall3(SYS_MEM_MAP, h, 0, 0); }
static inline int   mem_unmap(void *va)                { return (int)syscall3(SYS_MEM_UNMAP, (long)va, 0, 0); }
static inline long  mem_size(int h)                    { return syscall3(SYS_MEM_SIZE, h, 0, 0); }
static inline long  mem_phys(int h, size_t off)        { return syscall3(SYS_MEM_PHYS, h, (long)off, 0); }

/* ---- Donanim erisimi (sadece izin verilen suruculer) ---- */
static inline int  irq_bind(int irq, int h)           { return (int)syscall3(SYS_IRQ_BIND, irq, h, 0); }
static inline long io_in8(uint16_t port)              { return syscall3(SYS_IO_IN, port, 1, 0); }
static inline long io_out8(uint16_t port, uint8_t v)  { return syscall3(SYS_IO_OUT, port, 1, v); }
static inline long entropy(void *buf, size_t len)    { return syscall3(SYS_ENTROPY, (long)buf, (long)len, 0); }
static inline void *mmio_map(uint64_t phys, size_t size) { return (void *)syscall3(SYS_MMIO_MAP, (long)phys, (long)size, 0); }
static inline int  pci_info(struct pci_info *out)     { return (int)syscall3(SYS_PCI_INFO, (long)out, 0, 0); }
static inline long pci_read(int off, int width)       { return syscall3(SYS_PCI_READ, off, width, 0); }
static inline long pci_write(int off, int width, uint32_t v) { return syscall3(SYS_PCI_WRITE, off, width, v); }
static inline int  irq_bind_msi(int h)                { return (int)syscall3(SYS_IRQ_BIND_MSI, h, 0, 0); }

/* crt0: programin ortam degiskenleri ("AD=DEGER") */
extern char **environ;
const char *getenv(const char *name);

/* ipc.c */
void msg_init(struct ipc_msg *m, uint32_t type);
void msg_set_text(struct ipc_msg *m, const char *text);
int  ipc_call(int h, struct ipc_msg *req, struct ipc_msg *resp);  /* istek gonder, cevap bekle */
int  ipc_reply(struct ipc_msg *req, struct ipc_msg *resp);        /* istegin cevap portuna gonder ve kapat */
int  name_register(const char *name, int port);
int  name_lookup(const char *name);                               /* tutamak ya da -hata */
int  name_wait(const char *name, int timeout_ms);                 /* kaydolana kadar bekle */
/* Disk suruculeri: argv'deki "<surucu>-hazir" adlarini bekle (oncekiler numara alsin),
 * ilk bos "diskN" adini al (N ya da -hata), bitince "<ad>-hazir" olarak duyur. */
void storage_wait(int argc, char **argv);
int  disk_register(int port);
int  storage_ready(const char *driver, int port);

int printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int puts(const char *s);

/* ================= POSIX benzeri C kutuphanesi (lib/file.c, lib/malloc.c) =================
 * Hata olunca -1 doner, sebep errno'dadir (E_NOENT gibi; strerror ile Turkce aciklama). */
extern int errno;

#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#define S_IFDIR  0040000
#define S_IFREG  0100000
#define S_ISDIR(m) (((m) & S_IFDIR) != 0)
#define DT_DIR   4
#define DT_REG   8

struct stat { uint64_t st_size; uint32_t st_mode; int64_t st_mtime; };
struct dirent { char d_name[FS_NAME_MAX]; uint32_t d_type; uint64_t d_size; int64_t d_mtime; };
typedef struct dir_stream DIR;
struct fs_usage { uint64_t total, free, cluster_size; char label[16]; };

int   open(const char *path, int flags, ...);
int   close(int fd);
long  read(int fd, void *buf, size_t n);            /* fd 0: klavyeden bir satir */
long  write(int fd, const void *buf, size_t n);     /* fd 1, 2: ekran */
long  lseek(int fd, long off, int whence);
int   ftruncate(int fd, long size);
int   stat(const char *path, struct stat *st);
int   fstat(int fd, struct stat *st);
int   mkdir(const char *path, int mode);
int   rmdir(const char *path);
int   unlink(const char *path);
int   rename(const char *from, const char *to);
int   chdir(const char *path);
char *getcwd(char *buf, size_t size);
int   sync(void);
DIR  *opendir(const char *path);
struct dirent *readdir(DIR *d);
int   closedir(DIR *d);
const char *strerror(int e);

/* PyOs'a ozel yardimcilar */
int   fs_usage(struct fs_usage *u);                 /* disk boyutu ve bos alan (kok disk) */
int   fs_usage_at(const char *path, struct fs_usage *u);   /* yolun bulundugu disk */
int   fs_eject(const char *path);                   /* diski guvenle cikar (/disk1...) */
int   fs_volume_of(const char *path);               /* 0: kok disk, 1: /disk1 (takiliysa)... */
int   path_resolve(const char *path, char *out, size_t size);   /* mutlak, sade yol */
/* Diskteki programi baslat. argv NULL ile biter; extra: "AD=DEGER" ekleri (NULL ile biter, NULL olabilir).
 * Surec numarasi ya da -hata (errno da ayarlanir). */
long  spawn_program(const char *path, char *const argv[], char *const extra[]);
int   kbd_getkey(uint32_t *key, uint8_t *mods);     /* klavyeden bir tus (basilma) */
/* Ctrl+C basilinca tus yerine port'a CONSOLE_INTR_EVENT mesaji gelsin (terminal ya da
 * metin konsolu). port = -1: birak. */
int   console_intr(int port);
#define CONSOLE_INTR_EVENT 0x1005

void *malloc(size_t size);
void  free(void *p);
void *calloc(size_t n, size_t size);
void *realloc(void *p, size_t size);
char *strdup(const char *s);

/* ================= Ag (lib/net.c) =================
 * IPv4 adresleri tek sayidir: NET_IP(10, 0, 2, 2). Hata olunca -E_... doner. */
int   net_info(struct net_info *out);
int   net_resolve(const char *host, uint32_t *ip);          /* "10.0.2.2" ya da "ornek.com" */
long  net_ping(uint32_t ip, int seq, int timeout_ms);       /* gidis-donus ms ya da -hata */
int   net_set_dns(int index, uint32_t ip);                  /* DNS sunucusunu elle ayarla */
int   net_socket(int type);                                 /* NET_TCP / NET_UDP -> soket */
int   net_connect(int s, uint32_t ip, int port);
int   net_bind(int s, uint32_t ip, int port);
int   net_listen(int s);
int   net_accept(int s, uint32_t *ip, int *port);           /* yeni soket */
long  net_send(int s, const void *buf, size_t n);           /* TCP: hepsini gonderir */
long  net_recv(int s, void *buf, size_t n, int timeout_ms); /* 0: baglanti kapandi; zaman asimi 0 = sonsuz */
long  net_sendto(int s, const void *buf, size_t n, uint32_t ip, int port);
long  net_recvfrom(int s, void *buf, size_t n, uint32_t *ip, int *port, int timeout_ms);
int   net_close(int s);
int   net_sockname(int s, uint32_t *ip, int *port);
char *net_ip_str(uint32_t ip, char *out);                   /* out en az 16 bayt */
int   net_parse_ip(const char *s, uint32_t *ip);
/* IPv4 ya da IPv6 (struct net_addr). family: 4, 6 ya da 0 (once IPv4, yoksa IPv6) */
int   net_resolve_addr(const char *host, struct net_addr *a, int family);
int   net_connect_addr(int s, const struct net_addr *a, int port);
int   net_accept_addr(int s, struct net_addr *a, int *port);
long  net_ping_addr(const struct net_addr *a, int seq, int timeout_ms);
int   net_parse_addr(const char *s, struct net_addr *a);         /* "10.0.2.2" ya da "fec0::2" */
char *net_addr_str(const struct net_addr *a, char *out);         /* out en az NET_ADDR_STRLEN */
int   net_parse_ip6(const char *s, uint8_t out[16]);
char *net_ip6_str(const uint8_t a[16], char *out);

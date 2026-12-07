/* file.c - POSIX benzeri dosya fonksiyonlari: open, read, write, close...
 *
 * Program open("/belgeler/notlar.txt", O_RDONLY) dediginde aslinda burada
 * "dosya" servisine bir mesaj gonderilir. Dosya numaralari (fd) bu
 * kutuphanenin tablosundadir: 0 klavye, 1 ve 2 ekran, 3'ten sonrasi dosyalar.
 *
 * POSIX'teki gibi hata olunca -1 dondurulur ve sebep errno'ya yazilir. */
#include <pyos.h>
#include <pyos/fs.h>
#include <pyos/keyboard.h>
#include <pyos/console.h>

int errno;

/* ---- Dosya servisiyle baglanti ---- */

static int      fs = -1;
static uint8_t *fsbuf;
static int      fsbuf_h = -1;

static int fs_connect(void) {
    if (fs >= 0) { handle_close(fs); fs = -1; }
    int h = name_wait("dosya", 3000);
    if (h < 0) return h;
    if (fsbuf_h < 0) {
        fsbuf_h = mem_create(FS_BUFFER_SIZE, 0);
        if (fsbuf_h < 0) { handle_close(h); return fsbuf_h; }
        fsbuf = mem_map(fsbuf_h);
        if ((long)fsbuf < 0) { handle_close(h); return (int)(long)fsbuf; }
    }
    struct ipc_msg m, r;
    msg_init(&m, FS_ATTACH);
    m.cap = fsbuf_h;
    int err = ipc_call(h, &m, &r);
    if (!err) err = (int)r.arg[0];
    if (err < 0) { handle_close(h); return err; }
    fs = h;
    return 0;
}

/* Istegi gonder, cevabi m'ye yaz. Sonuc: arg0 (>= 0) ya da -hata. */
static long fs_call(struct ipc_msg *m) {
    if (fs < 0) { int e = fs_connect(); if (e < 0) return e; }
    struct ipc_msg r;
    int err = ipc_call(fs, m, &r);
    if (err == -E_PIPE) {                      /* servis yeniden baslamis olabilir */
        int e = fs_connect();
        if (e < 0) return e;
        err = ipc_call(fs, m, &r);
    }
    if (err) return err;
    *m = r;
    return r.arg[0];
}

static long fail(long e) { errno = (int)-e; return -1; }

/* ---- Yollar ---- */

static char cwd[FS_PATH_MAX];

static void cwd_init(void) {
    if (cwd[0]) return;
    const char *pwd = getenv("PWD");
    strncpy_safe(cwd, pwd && pwd[0] == '/' ? pwd : "/", sizeof cwd);
}

/* Goreli yolu mutlak yap, "." ve ".." parcalarini coz: "../a/./b" -> "/a/b" */
int path_resolve(const char *path, char *out, size_t size) {
    cwd_init();
    char tmp[FS_PATH_MAX * 2];
    if (path[0] == '/') strncpy_safe(tmp, path, sizeof tmp);
    else snprintf(tmp, sizeof tmp, "%s/%s", cwd, path);
    size_t n = 0;
    out[n++] = '/';
    char *p = tmp;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        char *end = strchr(p, '/');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        if (len == 1 && p[0] == '.') {
            /* bulundugu yer */
        } else if (len == 2 && p[0] == '.' && p[1] == '.') {
            if (n > 1) { n--; while (n > 1 && out[n - 1] != '/') n--; }   /* bir ust */
        } else {
            if (n > 1) { if (n + 1 >= size) return -E_NAMETOOLONG; out[n++] = '/'; }
            if (n + len >= size) return -E_NAMETOOLONG;
            memcpy(out + n, p, len);
            n += len;
        }
        p += len;
    }
    if (n > 1 && out[n - 1] == '/') n--;
    out[n] = '\0';
    return 0;
}

static long put_path(const char *path, size_t off) {
    char abs[FS_PATH_MAX];
    int e = path_resolve(path, abs, sizeof abs);
    if (e < 0) return e;
    if (fs < 0 && (e = fs_connect()) < 0) return e;
    memcpy(fsbuf + off, abs, strlen(abs) + 1);
    return (long)strlen(abs) + 1;
}

/* ---- Dosya numaralari ---- */

#define MAX_FD 32
struct fdesc { bool used; bool dir; int id; int flags; uint64_t off; };
static struct fdesc fds[MAX_FD];

static struct fdesc *fd_get(int fd) {
    if (fd < 3 || fd >= MAX_FD || !fds[fd].used) return NULL;
    return &fds[fd];
}

int open(const char *path, int flags, ...) {
    long e = put_path(path, 0);
    if (e < 0) return (int)fail(e);
    int fd = 3;
    while (fd < MAX_FD && fds[fd].used) fd++;
    if (fd == MAX_FD) return (int)fail(-E_MFILE);
    struct ipc_msg m;
    msg_init(&m, FS_OPEN);
    m.arg[0] = flags;
    long id = fs_call(&m);
    if (id < 0) return (int)fail(id);
    fds[fd] = (struct fdesc){ true, (m.arg[2] & FS_ATTR_DIR) != 0, (int)id, flags,
                              (flags & O_APPEND) ? (uint64_t)m.arg[1] : 0 };
    return fd;
}

int close(int fd) {
    struct fdesc *f = fd_get(fd);
    if (!f) return (int)fail(-E_BADF);
    struct ipc_msg m;
    msg_init(&m, FS_CLOSE);
    m.arg[0] = f->id;
    f->used = false;
    long e = fs_call(&m);
    return e < 0 ? (int)fail(e) : 0;
}

/* ---- Grafik terminal (KONSOL ortam degiskeni) ---- */

static int term = -2;                 /* -2: henuz bakilmadi, -1: terminal yok */

static int terminal(void) {
    if (term != -2) return term;
    term = -1;
    const char *name = getenv("KONSOL");
    if (name && *name) term = name_wait(name, 1000);
    if (term < 0) term = -1;
    return term;
}

static long terminal_write(const char *buf, size_t n) {
    int t = terminal();
    if (t < 0) return -1;
    for (size_t done = 0; done < n; ) {
        size_t chunk = n - done < IPC_DATA_MAX ? n - done : IPC_DATA_MAX;
        /* UTF-8 karakteri ikiye bolme */
        while (chunk < n - done && chunk > 1 && (buf[done + chunk] & 0xC0) == 0x80) chunk--;
        struct ipc_msg m, r;
        msg_init(&m, CON_WRITE);
        memcpy(m.data, buf + done, chunk);
        m.length = (uint32_t)chunk;
        if (ipc_call(t, &m, &r) < 0) { handle_close(t); term = -1; return done ? (long)done : -1; }
        done += chunk;
    }
    return (long)n;
}

/* ---- Klavye (fd 0) ---- */

static int kbd = -1;

int kbd_getkey(uint32_t *key, uint8_t *mods) {
    int t = terminal();
    if (t >= 0) {                                 /* pencerede calisiyoruz: tuslar terminalden */
        struct ipc_msg m, r;
        msg_init(&m, CON_READ_KEY);
        if (ipc_call(t, &m, &r) < 0 || r.arg[0] < 0) return -E_IO;
        *key = (uint32_t)r.arg[0];
        if (mods) *mods = (uint8_t)r.arg[1];
        return 0;
    }
    for (int attempt = 0; attempt < 50; attempt++) {
        if (kbd < 0) kbd = name_wait("klavye", 2000);
        if (kbd < 0) { sleep_ms(100); continue; }
        struct ipc_msg m, r;
        msg_init(&m, KBD_READ);
        int err = ipc_call(kbd, &m, &r);
        if (err == 0 && r.arg[0] >= 0) {
            if (!r.arg[2]) continue;              /* tus birakma olayi */
            *key = (uint32_t)r.arg[0];
            if (mods) *mods = (uint8_t)r.arg[1];
            return 0;
        }
        handle_close(kbd);                        /* surucu yeniden basliyor olabilir */
        kbd = -1;
        sleep_ms(50);
    }
    return -E_IO;
}

/* Basit satir okuma: yazilani ekranda gosterir, geri silme calisir. */
static long read_stdin(char *buf, size_t n) {
    static char line[512];
    static size_t have, pos;
    if (pos >= have) {
        have = pos = 0;
        for (;;) {
            uint32_t key;
            if (kbd_getkey(&key, NULL) < 0) return -E_IO;
            if (key == KEY_ENTER) { line[have++] = '\n'; write(1, "\n", 1); break; }
            if (key == KEY_BACKSPACE) {
                if (!have) continue;
                do have--; while (have && (line[have] & 0xC0) == 0x80);   /* UTF-8 karakterin tamami */
                write(1, "\b", 1);
                continue;
            }
            if (key >= KEY_SPECIAL || key < 0x20) continue;
            char enc[4];
            size_t k = utf8_encode(key, enc);
            if (have + k >= sizeof line - 1) continue;
            memcpy(line + have, enc, k);
            have += k;
            write(1, enc, k);
        }
    }
    size_t k = have - pos < n ? have - pos : n;
    memcpy(buf, line + pos, k);
    pos += k;
    return (long)k;
}

/* ---- Okuma ve yazma ---- */

long read(int fd, void *buf, size_t n) {
    if (fd == 0) { long r = read_stdin(buf, n); return r < 0 ? fail(r) : r; }
    struct fdesc *f = fd_get(fd);
    if (!f || (f->flags & O_ACCMODE) == O_WRONLY) return fail(-E_BADF);
    if (f->dir) return fail(-E_ISDIR);
    size_t done = 0;
    while (done < n) {
        size_t chunk = n - done < FS_BUFFER_SIZE ? n - done : FS_BUFFER_SIZE;
        struct ipc_msg m;
        msg_init(&m, FS_READ);
        m.arg[0] = f->id; m.arg[1] = (int64_t)f->off; m.arg[2] = (int64_t)chunk;
        long r = fs_call(&m);
        if (r < 0) return done ? (long)done : fail(r);
        memcpy((uint8_t *)buf + done, fsbuf, (size_t)r);
        done += (size_t)r;
        f->off += (uint64_t)r;
        if ((size_t)r < chunk) break;            /* dosyanin sonu */
    }
    return (long)done;
}

/* stdout bir dosyaya yonlendirilmisse (kabuk: komut > dosya) */
static int stdout_fd = -2;

static int redirected_stdout(void) {
    if (stdout_fd != -2) return stdout_fd;
    stdout_fd = -1;
    const char *path = getenv("STDOUT");
    if (path && *path) stdout_fd = open(path, O_WRONLY | O_CREAT | O_APPEND);
    return stdout_fd;
}

long write(int fd, const void *buf, size_t n) {
    if (fd == 1 || fd == 2) {
        int r = fd == 1 ? redirected_stdout() : -1;
        if (r < 0) {
            long w = terminal_write(buf, n);
            return w >= 0 ? w : syscall3(SYS_WRITE, fd, (long)buf, (long)n);
        }
        fd = r;
    }
    struct fdesc *f = fd_get(fd);
    if (!f || (f->flags & O_ACCMODE) == O_RDONLY) return fail(-E_BADF);
    size_t done = 0;
    while (done < n) {
        size_t chunk = n - done < FS_BUFFER_SIZE ? n - done : FS_BUFFER_SIZE;
        memcpy(fsbuf, (const uint8_t *)buf + done, chunk);
        struct ipc_msg m;
        msg_init(&m, FS_WRITE);
        m.arg[0] = f->id; m.arg[1] = (int64_t)f->off; m.arg[2] = (int64_t)chunk;
        long r = fs_call(&m);
        if (r < 0) return done ? (long)done : fail(r);
        done += (size_t)r;
        f->off += (uint64_t)r;
        if ((size_t)r < chunk) break;            /* disk dolu */
    }
    return (long)done;
}

long lseek(int fd, long off, int whence) {
    struct fdesc *f = fd_get(fd);
    if (!f) return fail(-E_BADF);
    long base = 0;
    if (whence == SEEK_CUR) base = (long)f->off;
    else if (whence == SEEK_END) {
        struct stat st;
        if (fstat(fd, &st) < 0) return -1;
        base = (long)st.st_size;
    } else if (whence != SEEK_SET) return fail(-E_INVAL);
    if (base + off < 0) return fail(-E_INVAL);
    f->off = (uint64_t)(base + off);
    return (long)f->off;
}

int ftruncate(int fd, long size) {
    struct fdesc *f = fd_get(fd);
    if (!f || (f->flags & O_ACCMODE) == O_RDONLY) return (int)fail(-E_BADF);
    struct ipc_msg m;
    msg_init(&m, FS_TRUNCATE);
    m.arg[0] = f->id; m.arg[1] = size;
    long r = fs_call(&m);
    return r < 0 ? (int)fail(r) : 0;
}

/* ---- Yol islemleri ---- */

static int path_op(uint32_t type, const char *path) {
    long e = put_path(path, 0);
    if (e < 0) return (int)fail(e);
    struct ipc_msg m;
    msg_init(&m, type);
    long r = fs_call(&m);
    return r < 0 ? (int)fail(r) : 0;
}

int mkdir(const char *path, int mode) { (void)mode; return path_op(FS_MKDIR, path); }
int unlink(const char *path)          { return path_op(FS_UNLINK, path); }

int rmdir(const char *path) {
    struct stat st;
    if (stat(path, &st) < 0) return -1;
    if (!S_ISDIR(st.st_mode)) return (int)fail(-E_NOTDIR);
    return path_op(FS_UNLINK, path);
}

int rename(const char *from, const char *to) {
    long a = put_path(from, 0);
    if (a < 0) return (int)fail(a);
    long b = put_path(to, (size_t)a);
    if (b < 0) return (int)fail(b);
    struct ipc_msg m;
    msg_init(&m, FS_RENAME);
    long r = fs_call(&m);
    return r < 0 ? (int)fail(r) : 0;
}

int stat(const char *path, struct stat *st) {
    long e = put_path(path, 0);
    if (e < 0) return (int)fail(e);
    struct ipc_msg m;
    msg_init(&m, FS_STAT);
    long r = fs_call(&m);
    if (r < 0) return (int)fail(r);
    st->st_size = (uint64_t)m.arg[1];
    st->st_mode = (m.arg[2] & FS_ATTR_DIR) ? S_IFDIR : S_IFREG;
    st->st_mtime = m.arg[3];
    return 0;
}

int fstat(int fd, struct stat *st) {
    struct fdesc *f = fd_get(fd);
    if (!f) return (int)fail(-E_BADF);
    struct ipc_msg m;
    msg_init(&m, FS_FSTAT);
    m.arg[0] = f->id;
    long r = fs_call(&m);
    if (r < 0) return (int)fail(r);
    st->st_size = (uint64_t)m.arg[1];
    st->st_mode = (m.arg[2] & FS_ATTR_DIR) ? S_IFDIR : S_IFREG;
    st->st_mtime = m.arg[3];
    return 0;
}

int sync(void) {
    struct ipc_msg m;
    msg_init(&m, FS_SYNC);
    long r = fs_call(&m);
    return r < 0 ? (int)fail(r) : 0;
}

int fs_usage(struct fs_usage *u) {
    struct ipc_msg m;
    msg_init(&m, FS_STATFS);
    long r = fs_call(&m);
    if (r < 0) return (int)fail(r);
    u->cluster_size = (uint64_t)m.arg[0];
    u->total = (uint64_t)m.arg[1] * u->cluster_size;
    u->free = (uint64_t)m.arg[2] * u->cluster_size;
    size_t n = m.length < sizeof u->label - 1 ? m.length : sizeof u->label - 1;
    memcpy(u->label, m.data, n);
    u->label[n] = '\0';
    return 0;
}

/* ---- Calisma klasoru ---- */

int chdir(const char *path) {
    char abs[FS_PATH_MAX];
    int e = path_resolve(path, abs, sizeof abs);
    if (e < 0) return (int)fail(e);
    struct stat st;
    if (stat(abs, &st) < 0) return -1;
    if (!S_ISDIR(st.st_mode)) return (int)fail(-E_NOTDIR);
    strncpy_safe(cwd, abs, sizeof cwd);
    return 0;
}

char *getcwd(char *buf, size_t size) {
    cwd_init();
    if (strlen(cwd) + 1 > size) { errno = E_NAMETOOLONG; return NULL; }
    strncpy_safe(buf, cwd, size);
    return buf;
}

/* ---- Klasor okuma ---- */

struct dir_stream {
    int           fd;
    uint64_t      next;          /* sunucudaki sira */
    int           count, pos;
    bool          end;
    struct dirent cur;
    struct fs_dirent ents[32];
};

DIR *opendir(const char *path) {
    int fd = open(path, O_RDONLY | O_DIRECTORY);
    if (fd < 0) return NULL;
    DIR *d = calloc(1, sizeof *d);
    if (!d) { close(fd); errno = E_NOMEM; return NULL; }
    d->fd = fd;
    return d;
}

struct dirent *readdir(DIR *d) {
    if (d->pos >= d->count) {
        if (d->end) return NULL;
        struct ipc_msg m;
        msg_init(&m, FS_READDIR);
        m.arg[0] = fds[d->fd].id;
        m.arg[1] = (int64_t)d->next;
        long r = fs_call(&m);
        if (r < 0) { fail(r); return NULL; }
        int max = (int)(sizeof d->ents / sizeof d->ents[0]);
        d->count = r < max ? (int)r : max;
        memcpy(d->ents, fsbuf, (size_t)d->count * sizeof d->ents[0]);
        d->next += (uint64_t)d->count;
        d->pos = 0;
        if (d->count == 0) { d->end = true; return NULL; }
    }
    struct fs_dirent *e = &d->ents[d->pos++];
    strncpy_safe(d->cur.d_name, e->name, sizeof d->cur.d_name);
    d->cur.d_type = (e->attr & FS_ATTR_DIR) ? DT_DIR : DT_REG;
    d->cur.d_size = e->size;
    d->cur.d_mtime = e->mtime;
    return &d->cur;
}

int closedir(DIR *d) {
    int r = close(d->fd);
    free(d);
    return r;
}

/* ---- Hata mesajlari ---- */

const char *strerror(int e) {
    switch (e) {
    case 0:              return "başarılı";
    case E_PERM:         return "izin yok";
    case E_NOENT:        return "böyle bir dosya ya da klasör yok";
    case E_IO:           return "disk hatası";
    case E_NOEXEC:       return "çalıştırılabilir bir program değil";
    case E_BADF:         return "geçersiz dosya numarası";
    case E_AGAIN:        return "dosya kullanımda";
    case E_NOMEM:        return "bellek yetmedi";
    case E_FAULT:        return "geçersiz adres";
    case E_EXIST:        return "zaten var";
    case E_NOTDIR:       return "klasör değil";
    case E_ISDIR:        return "bu bir klasör";
    case E_INVAL:        return "geçersiz ad ya da değer";
    case E_MFILE:        return "çok fazla açık dosya";
    case E_NOSPC:        return "diskte yer kalmadı";
    case E_PIPE:         return "karşı taraf yok";
    case E_NAMETOOLONG:  return "ad çok uzun";
    case E_NOSYS:        return "desteklenmiyor";
    case E_NOTEMPTY:     return "klasör boş değil";
    default:             return "bilinmeyen hata";
    }
}

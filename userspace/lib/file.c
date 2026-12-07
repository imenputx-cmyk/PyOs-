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

/* ---- Dosya servisleriyle baglanti ----
 * Her disk icin ayri bir dosya sunucusu vardir ("birim"): 0. birim "dosya"
 * (kok klasor), 1. birim "dosya1" (/disk1 klasoru), ... Yol hangi birime
 * dusuyorsa istek o sunucuya gider. Her sunucuyla ayri bir paylasilan tampon. */

#define MAX_VOL 4
struct vol { int fs; uint8_t *buf; int buf_h; int8_t state; };   /* state: 0 bilinmiyor, 1 var, -1 yok */
static struct vol vols[MAX_VOL] = { { -1, NULL, -1, 0 }, { -1, NULL, -1, 0 }, { -1, NULL, -1, 0 }, { -1, NULL, -1, 0 } };

static int fs_connect(int v) {
    struct vol *vo = &vols[v];
    if (vo->fs >= 0) { handle_close(vo->fs); vo->fs = -1; }
    char name[16] = "dosya";
    if (v) snprintf(name, sizeof name, "dosya%d", v);
    int h = v ? name_lookup(name) : name_wait(name, 3000);   /* ek disk yoksa beklemeyiz */
    if (h < 0) { if (v) vo->state = -1; return v ? -E_NOENT : h; }
    if (vo->buf_h < 0) {
        vo->buf_h = mem_create(FS_BUFFER_SIZE, 0);
        if (vo->buf_h < 0) { handle_close(h); return vo->buf_h; }
        vo->buf = mem_map(vo->buf_h);
        if ((long)vo->buf < 0) { handle_close(h); vo->buf = NULL; return -E_NOMEM; }
    }
    struct ipc_msg m, r;
    msg_init(&m, FS_ATTACH);
    m.cap = vo->buf_h;
    int err = ipc_call(h, &m, &r);
    if (!err) err = (int)r.arg[0];
    if (err < 0) { handle_close(h); return err; }
    vo->fs = h;
    vo->state = 1;
    return 0;
}

/* v. birim (ek disk) takili mi? Takili degilse her seferinde yeniden bakilir:
 * USB bellek sonradan takilabilir. */
static bool vol_present(int v) {
    if (v <= 0 || v >= MAX_VOL) return v == 0;
    if (vols[v].state <= 0) fs_connect(v);
    return vols[v].state > 0;
}

/* Istegi v. birime gonder, cevabi m'ye yaz. Sonuc: arg0 (>= 0) ya da -hata. */
static long fs_call_vol(int v, struct ipc_msg *m) {
    if (vols[v].fs < 0) { int e = fs_connect(v); if (e < 0) return e; }
    struct ipc_msg r;
    int err = ipc_call(vols[v].fs, m, &r);
    if (err == -E_PIPE) {                      /* servis yeniden baslamis olabilir */
        int e = fs_connect(v);
        if (e < 0) return e;
        err = ipc_call(vols[v].fs, m, &r);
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

/* "/disk2/a/b" -> birim 2, "/a/b". Ek disk takili degilse her sey 0. birimde. */
static int vol_of(const char *abs, const char **rest) {
    *rest = abs;
    if (strncmp(abs, "/disk", 5) != 0 || abs[5] < '1' || abs[5] >= '0' + MAX_VOL) return 0;
    if (abs[6] != '\0' && abs[6] != '/') return 0;
    int v = abs[5] - '0';
    if (!vol_present(v)) return 0;
    *rest = abs[6] ? abs + 6 : "/";
    return v;
}

/* Yolu coz, ait oldugu birimin tamponuna (off konumuna) yaz. *vol: birim. */
static long put_path(const char *path, size_t off, int *vol) {
    char abs[FS_PATH_MAX];
    int e = path_resolve(path, abs, sizeof abs);
    if (e < 0) return e;
    const char *rest;
    int v = vol_of(abs, &rest);
    if (vols[v].fs < 0 && (e = fs_connect(v)) < 0) return e;
    memcpy(vols[v].buf + off, rest, strlen(rest) + 1);
    *vol = v;
    return (long)strlen(rest) + 1;
}

/* ---- Dosya numaralari ---- */

#define MAX_FD 32
struct fdesc { bool used; bool dir; int id; int flags; uint64_t off; int vol; };
static struct fdesc fds[MAX_FD];

static struct fdesc *fd_get(int fd) {
    if (fd < 3 || fd >= MAX_FD || !fds[fd].used) return NULL;
    return &fds[fd];
}

int open(const char *path, int flags, ...) {
    int vol;
    long e = put_path(path, 0, &vol);
    if (e < 0) return (int)fail(e);
    int fd = 3;
    while (fd < MAX_FD && fds[fd].used) fd++;
    if (fd == MAX_FD) return (int)fail(-E_MFILE);
    struct ipc_msg m;
    msg_init(&m, FS_OPEN);
    m.arg[0] = flags;
    long id = fs_call_vol(vol, &m);
    if (id < 0) return (int)fail(id);
    fds[fd] = (struct fdesc){ true, (m.arg[2] & FS_ATTR_DIR) != 0, (int)id, flags,
                              (flags & O_APPEND) ? (uint64_t)m.arg[1] : 0, vol };
    return fd;
}

int close(int fd) {
    struct fdesc *f = fd_get(fd);
    if (!f) return (int)fail(-E_BADF);
    struct ipc_msg m;
    msg_init(&m, FS_CLOSE);
    m.arg[0] = f->id;
    f->used = false;
    long e = fs_call_vol(f->vol, &m);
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

int console_intr(int port) {
    struct ipc_msg m, r;
    int t = terminal();
    msg_init(&m, t >= 0 ? CON_INTR : KBD_INTR);
    m.cap = port >= 0 ? port : IPC_NO_HANDLE;
    if (t >= 0) return ipc_call(t, &m, &r);
    if (kbd < 0) kbd = name_wait("klavye", 500);
    if (kbd < 0) return -E_IO;
    return ipc_call(kbd, &m, &r);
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
        long r = fs_call_vol(f->vol, &m);
        if (r < 0) return done ? (long)done : fail(r);
        memcpy((uint8_t *)buf + done, vols[f->vol].buf, (size_t)r);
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
        memcpy(vols[f->vol].buf, (const uint8_t *)buf + done, chunk);
        struct ipc_msg m;
        msg_init(&m, FS_WRITE);
        m.arg[0] = f->id; m.arg[1] = (int64_t)f->off; m.arg[2] = (int64_t)chunk;
        long r = fs_call_vol(f->vol, &m);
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
    long r = fs_call_vol(f->vol, &m);
    return r < 0 ? (int)fail(r) : 0;
}

/* ---- Yol islemleri ---- */

static int path_op(uint32_t type, const char *path) {
    int vol;
    long e = put_path(path, 0, &vol);
    if (e < 0) return (int)fail(e);
    struct ipc_msg m;
    msg_init(&m, type);
    long r = fs_call_vol(vol, &m);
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
    int va, vb;
    long a = put_path(from, 0, &va);
    if (a < 0) return (int)fail(a);
    char abs[FS_PATH_MAX];
    if (path_resolve(to, abs, sizeof abs) < 0) return (int)fail(-E_NAMETOOLONG);
    const char *rest;
    if (vol_of(abs, &rest) != va) return (int)fail(-E_XDEV);   /* baska diske tasima: kopyala + sil */
    long b = put_path(to, (size_t)a, &vb);
    if (b < 0) return (int)fail(b);
    struct ipc_msg m;
    msg_init(&m, FS_RENAME);
    long r = fs_call_vol(va, &m);
    return r < 0 ? (int)fail(r) : 0;
}

int stat(const char *path, struct stat *st) {
    int vol;
    long e = put_path(path, 0, &vol);
    if (e < 0) return (int)fail(e);
    struct ipc_msg m;
    msg_init(&m, FS_STAT);
    long r = fs_call_vol(vol, &m);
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
    long r = fs_call_vol(f->vol, &m);
    if (r < 0) return (int)fail(r);
    st->st_size = (uint64_t)m.arg[1];
    st->st_mode = (m.arg[2] & FS_ATTR_DIR) ? S_IFDIR : S_IFREG;
    st->st_mtime = m.arg[3];
    return 0;
}

int sync(void) {
    long r = 0;
    for (int v = 0; v < MAX_VOL; v++) {
        if (v && vols[v].fs < 0) continue;       /* hic kullanilmamis ek disk */
        struct ipc_msg m;
        msg_init(&m, FS_SYNC);
        long e = fs_call_vol(v, &m);
        if (e < 0 && r == 0) r = e;
    }
    return r < 0 ? (int)fail(r) : 0;
}

int fs_usage(struct fs_usage *u) { return fs_usage_at("/", u); }

int fs_eject(const char *path) {
    char abs[FS_PATH_MAX];
    if (path_resolve(path, abs, sizeof abs) < 0) return (int)fail(-E_NAMETOOLONG);
    const char *rest;
    int vol = vol_of(abs, &rest);
    if (vol == 0) return (int)fail(-E_BUSY);              /* kok disk cikarilamaz */
    struct ipc_msg m;
    msg_init(&m, FS_UNMOUNT);
    long r = fs_call_vol(vol, &m);
    if (r < 0) return (int)fail(r);
    handle_close(vols[vol].fs);
    vols[vol].fs = -1;
    vols[vol].state = 0;
    return 0;
}

int fs_volume_of(const char *path) {
    char abs[FS_PATH_MAX];
    if (path_resolve(path, abs, sizeof abs) < 0) return 0;
    const char *rest;
    return vol_of(abs, &rest);
}

int fs_usage_at(const char *path, struct fs_usage *u) {
    char abs[FS_PATH_MAX];
    if (path_resolve(path, abs, sizeof abs) < 0) return (int)fail(-E_NAMETOOLONG);
    const char *rest;
    int vol = vol_of(abs, &rest);
    struct ipc_msg m;
    msg_init(&m, FS_STATFS);
    long r = fs_call_vol(vol, &m);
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
    bool          root;          /* kok klasor: sonuna ek diskler ("disk1"...) eklenir */
    int           extra;         /* siradaki ek disk */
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
    char abs[FS_PATH_MAX];
    d->root = fds[fd].vol == 0 && path_resolve(path, abs, sizeof abs) == 0 && strcmp(abs, "/") == 0;
    d->extra = 1;
    return d;
}

struct dirent *readdir(DIR *d) {
    if (d->pos >= d->count) {
        if (d->end) return NULL;
        struct ipc_msg m;
        msg_init(&m, FS_READDIR);
        m.arg[0] = fds[d->fd].id;
        m.arg[1] = (int64_t)d->next;
        long r = fs_call_vol(fds[d->fd].vol, &m);
        if (r < 0) { fail(r); return NULL; }
        int max = (int)(sizeof d->ents / sizeof d->ents[0]);
        d->count = r < max ? (int)r : max;
        memcpy(d->ents, vols[fds[d->fd].vol].buf, (size_t)d->count * sizeof d->ents[0]);
        d->next += (uint64_t)d->count;
        d->pos = 0;
        if (d->count == 0) {
            d->end = true;
            /* Kokte ek diskleri klasor gibi goster */
            while (d->root && d->extra < MAX_VOL) {
                int v = d->extra++;
                if (!vol_present(v)) continue;
                memset(&d->cur, 0, sizeof d->cur);
                snprintf(d->cur.d_name, sizeof d->cur.d_name, "disk%d", v);
                d->cur.d_type = DT_DIR;
                return &d->cur;
            }
            return NULL;
        }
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
    case E_SRCH:         return "böyle bir süreç yok";
    case E_INTR:         return "kesildi";
    case E_XDEV:         return "farklı diskler arasında taşınamaz";
    case E_ADDRINUSE:    return "adres kullanımda";
    case E_BUSY:         return "meşgul (başka bir program kullanıyor)";
    case E_NETUNREACH:   return "ağa ulaşılamıyor";
    case E_CONNRESET:    return "bağlantı karşı tarafça kesildi";
    case E_NOTCONN:      return "bağlı değil";
    case E_TIMEDOUT:     return "süre doldu";
    case E_CONNREFUSED:  return "bağlantı reddedildi";
    case E_HOSTUNREACH:  return "bilgisayara ulaşılamıyor";
    case E_NOHOST:       return "bu ad bulunamadı (DNS)";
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

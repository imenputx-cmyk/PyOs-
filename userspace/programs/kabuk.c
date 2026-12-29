/* kabuk - PyOs ++ komut satiri (kullanici alaninda).
 *
 * Komutlari okur, kendisi bilenleri (ls, cd, cat...) calistirir; digerlerini
 * diskteki /bin klasorunde arayip program olarak baslatir ve bitmesini bekler.
 *
 *   komut arguman "bosluklu arguman" > dosya     (ciktiyi dosyaya yaz)
 *   komut >> dosya                               (dosyanin sonuna ekle)
 *
 * Satir duzenleme: sol/sag ok, Home/End, Delete, yukari/asagi (gecmis), Tab (tamamlama). */
#include <pyos.h>
#include <pyos/keyboard.h>
#include <pyos/time.h>

#define C_RESET  "\033[0m"
#define C_GREEN  "\033[32m"
#define C_BLUE   "\033[34m"
#define C_RED    "\033[31m"
#define C_GRAY   "\033[90m"
#define C_YELLOW "\033[33m"

#define LINE_MAX 256
#define MAX_ARGS 32
#define HISTORY  32

/* ---- Cikti: ekrana ya da yonlendirilen dosyaya ---- */
static int out_fd = 1;

static void out(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void out(const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n > (int)sizeof buf - 1) n = (int)sizeof buf - 1;
    write(out_fd, buf, (size_t)n);
}

static void err(const char *what, const char *arg) {
    printf(C_RED "%s: %s: %s" C_RESET "\n", what, arg, strerror(errno));
}

/* ================= Komutlar ================= */

static void format_size(uint64_t b, char *out, size_t n) {
    if (b < 1024) snprintf(out, n, "%lu B", (unsigned long)b);
    else if (b < 1024 * 1024) snprintf(out, n, "%lu.%lu KiB", (unsigned long)(b / 1024), (unsigned long)(b % 1024 * 10 / 1024));
    else snprintf(out, n, "%lu.%lu MiB", (unsigned long)(b >> 20), (unsigned long)((b & 0xFFFFF) * 10 >> 20));
}

static void format_time(int64_t t, char *out, size_t n) {
    if (!t) { snprintf(out, n, "                "); return; }
    struct civil_time c;
    unix_to_civil(t + TIMEZONE_OFFSET, &c);
    snprintf(out, n, "%02d.%02d.%04d %02d:%02d", c.day, c.month, c.year, c.hour, c.minute);
}

/* Klasor girdilerini ada gore sirala (klasorler once) */
struct entry { char name[FS_NAME_MAX]; bool dir; uint64_t size; int64_t mtime; };

static int entry_cmp(const struct entry *a, const struct entry *b) {
    if (a->dir != b->dir) return a->dir ? -1 : 1;
    return strcmp(a->name, b->name);
}

static int list_dir(const char *path, bool long_fmt) {
    struct stat st;
    if (stat(path, &st) < 0) { err("ls", path); return 1; }
    if (!S_ISDIR(st.st_mode)) {
        char size[24];
        format_size(st.st_size, size, sizeof size);
        out("%s  %s\n", path, size);
        return 0;
    }
    DIR *d = opendir(path);
    if (!d) { err("ls", path); return 1; }
    size_t cap = 64, n = 0;
    struct entry *ents = malloc(cap * sizeof *ents);
    struct dirent *e;
    while (ents && (e = readdir(d))) {
        if (n == cap) { cap *= 2; ents = realloc(ents, cap * sizeof *ents); if (!ents) break; }
        strncpy_safe(ents[n].name, e->d_name, sizeof ents[n].name);
        ents[n].dir = e->d_type == DT_DIR;
        ents[n].size = e->d_size;
        ents[n].mtime = e->d_mtime;
        n++;
    }
    closedir(d);
    if (!ents) { printf("ls: bellek yetmedi\n"); return 1; }
    for (size_t i = 1; i < n; i++) {                  /* eklemeli siralama: kucuk listeler icin yeterli */
        struct entry tmp = ents[i];
        size_t j = i;
        while (j > 0 && entry_cmp(&ents[j - 1], &tmp) > 0) { ents[j] = ents[j - 1]; j--; }
        ents[j] = tmp;
    }
    bool color = out_fd == 1;
    if (long_fmt) {
        for (size_t i = 0; i < n; i++) {
            char size[24], date[24];
            format_size(ents[i].size, size, sizeof size);
            format_time(ents[i].mtime, date, sizeof date);
            if (ents[i].dir) out("%s  %10s  %s%s/%s\n", date, "<klasör>", color ? C_BLUE : "", ents[i].name, color ? C_RESET : "");
            else out("%s  %10s  %s\n", date, size, ents[i].name);
        }
        out("%lu girdi\n", (unsigned long)n);
    } else {
        for (size_t i = 0; i < n; i++) {
            if (ents[i].dir) out("%s%s/%s  ", color ? C_BLUE : "", ents[i].name, color ? C_RESET : "");
            else out("%s  ", ents[i].name);
        }
        if (n) out("\n");
    }
    free(ents);
    return 0;
}

static int cmd_ls(int argc, char **argv) {
    bool long_fmt = false;
    int paths = 0, rc = 0;
    for (int i = 1; i < argc; i++) if (strcmp(argv[i], "-l") == 0) long_fmt = true;
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '-') continue;
        if (paths++ || argc > 3) out("%s:\n", argv[i]);
        rc |= list_dir(argv[i], long_fmt);
    }
    if (!paths) rc = list_dir(".", long_fmt);
    return rc;
}

static int cmd_cd(int argc, char **argv) {
    const char *to = argc > 1 ? argv[1] : "/";
    if (chdir(to) < 0) { err("cd", to); return 1; }
    return 0;
}

static int cmd_pwd(int argc, char **argv) {
    (void)argc; (void)argv;
    char buf[FS_PATH_MAX];
    out("%s\n", getcwd(buf, sizeof buf));
    return 0;
}

static int cmd_cat(int argc, char **argv) {
    if (argc < 2) { printf("kullanım: cat <dosya> [dosya...]\n"); return 1; }
    static char buf[4096];
    int rc = 0;
    for (int i = 1; i < argc; i++) {
        int fd = open(argv[i], O_RDONLY);
        if (fd < 0) { err("cat", argv[i]); rc = 1; continue; }
        long n;
        while ((n = read(fd, buf, sizeof buf)) > 0) write(out_fd, buf, (size_t)n);
        if (n < 0) { err("cat", argv[i]); rc = 1; }
        close(fd);
    }
    return rc;
}

static int cmd_echo(int argc, char **argv) {
    for (int i = 1; i < argc; i++) out("%s%s", argv[i], i + 1 < argc ? " " : "");
    out("\n");
    return 0;
}

/* mkdir -p: aradaki klasorleri de olusturur, var olanlara hata vermez */
static int mkdir_parents(const char *path) {
    char buf[FS_PATH_MAX];
    if (path_resolve(path, buf, sizeof buf) < 0) return -1;
    for (char *p = buf + 1; ; p++) {
        if (*p != '/' && *p) continue;
        char saved = *p;
        *p = '\0';
        struct stat st;
        if (stat(buf, &st) < 0) {
            if (mkdir(buf, 0) < 0) return -1;
        } else if (!S_ISDIR(st.st_mode)) {
            errno = E_NOTDIR; return -1;
        }
        if (!saved) return 0;
        *p = saved;
    }
}

static int cmd_mkdir(int argc, char **argv) {
    bool parents = argc > 1 && strcmp(argv[1], "-p") == 0;
    if (argc < 2 + parents) { printf("kullanım: mkdir [-p] <klasör> [klasör...]\n"); return 1; }
    int rc = 0;
    for (int i = 1 + parents; i < argc; i++)
        if ((parents ? mkdir_parents(argv[i]) : mkdir(argv[i], 0)) < 0) { err("mkdir", argv[i]); rc = 1; }
    return rc;
}

static int remove_tree(const char *path) {
    struct stat st;
    if (stat(path, &st) < 0) { err("rm", path); return 1; }
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (!d) { err("rm", path); return 1; }
        /* Once adlari topla: silerken klasoru okumaya devam etmek sirayi bozar */
        char **names = NULL;
        size_t n = 0;
        struct dirent *e;
        while ((e = readdir(d))) {
            names = realloc(names, (n + 1) * sizeof *names);
            size_t len = strlen(path) + strlen(e->d_name) + 2;
            names[n] = malloc(len);
            snprintf(names[n], len, "%s/%s", path, e->d_name);
            n++;
        }
        closedir(d);
        int rc = 0;
        for (size_t i = 0; i < n; i++) { rc |= remove_tree(names[i]); free(names[i]); }
        free(names);
        if (rc) return rc;
        if (rmdir(path) < 0) { err("rm", path); return 1; }
        return 0;
    }
    if (unlink(path) < 0) { err("rm", path); return 1; }
    return 0;
}

static int cmd_rm(int argc, char **argv) {
    bool recursive = false;
    int rc = 0, count = 0;
    for (int i = 1; i < argc; i++) if (strcmp(argv[i], "-r") == 0) recursive = true;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-r") == 0) continue;
        count++;
        struct stat st;
        if (stat(argv[i], &st) < 0) { err("rm", argv[i]); rc = 1; continue; }
        if (S_ISDIR(st.st_mode) && !recursive) {
            if (rmdir(argv[i]) < 0) {
                if (errno == E_NOTEMPTY) printf(C_RED "rm: %s: klasör boş değil (içindekilerle silmek için: rm -r)" C_RESET "\n", argv[i]);
                else err("rm", argv[i]);
                rc = 1;
            }
            continue;
        }
        rc |= recursive ? remove_tree(argv[i]) : (unlink(argv[i]) < 0 ? (err("rm", argv[i]), 1) : 0);
    }
    if (!count) { printf("kullanım: rm [-r] <dosya|klasör> ...\n"); return 1; }
    return rc;
}

/* Hedef bir klasorse dosyayi onun icine koy: "mv a.txt belgeler" -> belgeler/a.txt */
static void target_path(const char *src, const char *dst, char *out, size_t n) {
    struct stat st;
    if (stat(dst, &st) == 0 && S_ISDIR(st.st_mode)) {
        const char *base = strrchr(src, '/');
        snprintf(out, n, "%s/%s", dst, base ? base + 1 : src);
    } else {
        strncpy_safe(out, dst, n);
    }
}

static int copy_file(const char *from, const char *to);

static int cmd_mv(int argc, char **argv) {
    if (argc != 3) { printf("kullanım: mv <kaynak> <hedef>\n"); return 1; }
    char to[FS_PATH_MAX];
    target_path(argv[1], argv[2], to, sizeof to);
    if (rename(argv[1], to) == 0) return 0;
    if (errno == E_XDEV) {                       /* baska diske: kopyala, sonra sil */
        struct stat st;
        if (stat(argv[1], &st) == 0 && S_ISDIR(st.st_mode)) {
            printf(C_RED "mv: klasörler başka diske taşınamaz (önce cp ile kopyalayın)" C_RESET "\n");
            return 1;
        }
        if (copy_file(argv[1], to) != 0) return 1;
        if (unlink(argv[1]) < 0) { err("mv", argv[1]); return 1; }
        return 0;
    }
    err("mv", argv[1]);
    return 1;
}

static int copy_file(const char *from, const char *to) {
    int in = open(from, O_RDONLY);
    if (in < 0) { err("cp", from); return 1; }
    int o = open(to, O_WRONLY | O_CREAT | O_TRUNC);
    if (o < 0) { err("cp", to); close(in); return 1; }
    char *buf = malloc(65536);
    long n, rc = 0;
    while (buf && (n = read(in, buf, 65536)) > 0) {
        if (write(o, buf, (size_t)n) != n) { err("cp", to); rc = 1; break; }
    }
    free(buf);
    close(in);
    close(o);
    return (int)rc;
}

static int cmd_cp(int argc, char **argv) {
    if (argc != 3) { printf("kullanım: cp <kaynak> <hedef>\n"); return 1; }
    struct stat st;
    if (stat(argv[1], &st) == 0 && S_ISDIR(st.st_mode)) { printf("cp: klasör kopyalama henüz yok\n"); return 1; }
    char to[FS_PATH_MAX];
    target_path(argv[1], argv[2], to, sizeof to);
    return copy_file(argv[1], to);
}

static int cmd_touch(int argc, char **argv) {
    if (argc < 2) { printf("kullanım: touch <dosya> [dosya...]\n"); return 1; }
    int rc = 0;
    for (int i = 1; i < argc; i++) {
        int fd = open(argv[i], O_WRONLY | O_CREAT);
        if (fd < 0) { err("touch", argv[i]); rc = 1; } else close(fd);
    }
    return rc;
}

static int cmd_eject(int argc, char **argv) {
    if (argc < 2) { printf("kullanım: eject </disk1|/disk2|/disk3>\n"); return 1; }
    if (fs_volume_of(argv[1]) == 0) { printf("eject: %s bir ek disk değil (kök disk çıkarılamaz)\n", argv[1]); return 1; }
    if (fs_eject(argv[1]) < 0) { err("eject", argv[1]); return 1; }
    out("%s: bütün veriler yazıldı, disk artık güvenle çıkarılabilir\n", argv[1]);
    return 0;
}

static int cmd_df(int argc, char **argv) {
    (void)argc; (void)argv;
    /* Kok disk ve takili ek diskler (/disk1, /disk2, /disk3) */
    static const char *const mounts[] = { "/", "/disk1", "/disk2", "/disk3" };
    for (int i = 0; i < 4; i++) {
        struct fs_usage u;
        if (i && fs_volume_of(mounts[i]) != i) continue;     /* bu disk takili degil */
        if (fs_usage_at(mounts[i], &u) < 0) { if (!i) { err("df", "/"); return 1; } continue; }
        char total[24], used[24], freeb[24];
        format_size(u.total, total, sizeof total);
        format_size(u.total - u.free, used, sizeof used);
        format_size(u.free, freeb, sizeof freeb);
        out("%-7s \"%s\" (FAT32): %s, %s kullanımda, %s boş (%%%lu dolu)\n", mounts[i], u.label, total, used, freeb,
            (unsigned long)(u.total ? (u.total - u.free) * 100 / u.total : 0));
    }
    return 0;
}

static int cmd_date(int argc, char **argv) {
    (void)argc; (void)argv;
    static const char *months[] = { "Ocak", "Şubat", "Mart", "Nisan", "Mayıs", "Haziran", "Temmuz",
                                    "Ağustos", "Eylül", "Ekim", "Kasım", "Aralık" };
    struct civil_time c;
    unix_to_civil(time_now() + TIMEZONE_OFFSET, &c);
    out("%d %s %d, %02d:%02d:%02d\n", c.day, months[(c.month - 1) % 12], c.year, c.hour, c.minute, c.second);
    return 0;
}

static int cmd_clear(int argc, char **argv) { (void)argc; (void)argv; printf("\033[2J"); return 0; }

static int cmd_help(int argc, char **argv);
static int cmd_exit(int argc, char **argv) { (void)argc; (void)argv; return -1000; }

struct command {
    const char *name, *alias, *help;
    int (*fn)(int argc, char **argv);
};

static const struct command commands[] = {
    { "yardım",  "help",   "Bu listeyi gösterir",                       cmd_help },
    { "ls",      "liste",  "Klasördekileri listeler (-l: ayrıntılı)",   cmd_ls },
    { "cd",      "gir",    "Klasöre girer (cd .. : bir üste)",          cmd_cd },
    { "pwd",     "nerede", "Bulunduğun klasör",                          cmd_pwd },
    { "cat",     "göster", "Dosyanın içeriğini gösterir",               cmd_cat },
    { "echo",    "yaz",    "Metni yazar (yaz merhaba > dosya.txt)",     cmd_echo },
    { "mkdir",   "klasör", "Klasör oluşturur (-p: aradakilerle birlikte)", cmd_mkdir },
    { "touch",   "oluştur","Boş dosya oluşturur",                        cmd_touch },
    { "rm",      "sil",    "Dosya ya da klasör siler (-r: içiyle)",     cmd_rm },
    { "mv",      "taşı",   "Taşır ya da adını değiştirir",               cmd_mv },
    { "cp",      "kopyala","Dosya kopyalar",                             cmd_cp },
    { "df",      "disk",   "Disk kullanımı",                             cmd_df },
    { "eject",   "çıkar",  "Diski güvenle çıkarır (çıkar /disk1)",       cmd_eject },
    { "date",    "tarih",  "Tarih ve saat",                              cmd_date },
    { "clear",   "temizle","Ekranı temizler",                            cmd_clear },
    { "exit",    "çıkış",  "Kabuktan çıkar (çekirdek kabuğuna döner)",   cmd_exit },
};
#define COMMAND_COUNT (sizeof commands / sizeof commands[0])

static int cmd_help(int argc, char **argv) {
    (void)argc; (void)argv;
    out("Komutlar (Türkçe adlarıyla da yazılabilir):\n");
    for (size_t i = 0; i < COMMAND_COUNT; i++) {
        char names[48];
        snprintf(names, sizeof names, "%s, %s", commands[i].name, commands[i].alias);
        out("  %s", names);
        for (size_t n = utf8_length(names); n < 20; n++) out(" ");
        out("%s\n", commands[i].help);
    }
    out("\nDiğer her şey /bin klasöründe program olarak aranır. Programlar:\n ");
    DIR *d = opendir("/bin");
    struct dirent *e;
    while (d && (e = readdir(d))) out(" %s", e->d_name);
    if (d) closedir(d);
    out("\n\nÇıktıyı dosyaya yazmak: komut > dosya   (sonuna eklemek: >>)\n");
    out("Beklemeden çalıştırmak: komut &   (örn. cal müzik.wav &)\n");
    out("Ses kaydı: kaydet ses.wav 5     (sonra: cal ses.wav)\n");
    out("Tuşlar: ←/→ imleç, ↑/↓ geçmiş, Tab tamamlama\n");
    return 0;
}

/* ================= Program calistirma ================= */

static int run_program(int argc, char **argv, const char *redirect, bool append, bool background) {
    char path[FS_PATH_MAX];
    if (strchr(argv[0], '/')) strncpy_safe(path, argv[0], sizeof path);
    else snprintf(path, sizeof path, "/bin/%s", argv[0]);

    /* Ortam: calisma klasoru ve (varsa) ciktinin gidecegi dosya */
    char cwd[FS_PATH_MAX], pwd[FS_PATH_MAX + 8], out[FS_PATH_MAX + 8];
    snprintf(pwd, sizeof pwd, "PWD=%s", getcwd(cwd, sizeof cwd));
    char *extra[3] = { pwd, NULL, NULL };
    if (redirect) {
        char abs[FS_PATH_MAX];
        path_resolve(redirect, abs, sizeof abs);
        int o = open(abs, O_WRONLY | O_CREAT | (append ? 0 : O_TRUNC));   /* once olustur / bosalt */
        if (o < 0) { err("kabuk", redirect); return 1; }
        close(o);
        snprintf(out, sizeof out, "STDOUT=%s", abs);
        extra[1] = out;
    }
    argv[argc] = NULL;
    long pid = spawn_program(path, argv, extra);
    if (pid < 0) {
        if (pid == -E_NOENT) printf(C_RED "%s: böyle bir komut ya da program yok" C_RESET " (yardım yazın)\n", argv[0]);
        else if (pid == -E_NOEXEC || pid == -E_ISDIR) printf(C_RED "%s: program değil" C_RESET "\n", argv[0]);
        else printf(C_RED "%s: başlatılamadı (%s)" C_RESET "\n", argv[0], strerror((int)-pid));
        return pid == -E_NOENT ? 127 : 126;
    }
    if (background) {                            /* komut & : beklemeden devam et */
        printf("[%ld] arka planda çalışıyor\n", pid);
        return 0;
    }
    /* Program bitene kadar bekle. Bu sirada Ctrl+C basilirsa konsol (terminal ya da
     * klavye surucusu) bize haber verir; programi (ve baslattiklarini) durdururuz. */
    int ip = port_create();
    if (ip >= 0 && console_intr(ip) == 0 && timer_set(ip, 10, 20) == 0) {
        while (proc_alive(pid)) {
            struct ipc_msg m;
            if (port_recv(ip, &m) < 0) break;
            if (m.cap >= 0) handle_close(m.cap);
            if (m.reply >= 0) handle_close(m.reply);
            if (m.type == CONSOLE_INTR_EVENT && kill(pid) == 0) break;   /* wait_pid kapanmasini bekler */
        }
        timer_set(ip, 0, 0);
        console_intr(-1);
    }
    if (ip >= 0) handle_close(ip);
    long code = wait_pid(pid);
    if (code == EXIT_KILLED) printf(C_YELLOW "^C" C_RESET "\n");
    else if (code == -1) {
        const char *base = strrchr(path, '/');
        printf(C_RED "[%s çöktü]" C_RESET "\n", base ? base + 1 : path);
    }
    return (int)code;
}

/* ================= Satir ayristirma ================= */

/* Bosluklara gore bol; "tirnak icindeki" bosluklar ayirmaz. > ve >> yonlendirme. */
static int parse(char *line, char **argv, char **redirect, bool *append) {
    int argc = 0;
    *redirect = NULL;
    *append = false;
    char *p = line, *w = line;
    while (*p) {
        while (*p == ' ') p++;
        if (!*p) break;
        if (*p == '>') {
            *append = p[1] == '>';
            p += *append ? 2 : 1;
            while (*p == ' ') p++;
            *redirect = w;
        } else {
            if (argc >= MAX_ARGS - 1) return -1;
            argv[argc++] = w;
        }
        bool quoted = false;
        while (*p && (quoted || (*p != ' ' && *p != '>'))) {
            if (*p == '"') { quoted = !quoted; p++; continue; }
            *w++ = *p++;
        }
        if (*p == ' ') p++;
        *w++ = '\0';
        if (*redirect == w - 1) *redirect = NULL;   /* > sonrasi ad yok */
    }
    argv[argc] = NULL;
    return argc;
}

static int execute(char *line) {
    char *argv[MAX_ARGS], *redirect;
    bool append;
    int argc = parse(line, argv, &redirect, &append);
    if (argc < 0) { printf("kabuk: çok fazla argüman\n"); return 1; }
    if (argc == 0) return 0;
    bool background = false;                     /* sonda & varsa arka planda calistir */
    size_t last = strlen(argv[argc - 1]);
    if (argv[argc - 1][last - 1] == '&') {
        background = true;
        if (last == 1) argv[--argc] = NULL; else argv[argc - 1][last - 1] = '\0';
        if (argc == 0) return 0;
    }

    for (size_t i = 0; i < COMMAND_COUNT; i++) {
        if (strcmp(argv[0], commands[i].name) != 0 && strcmp(argv[0], commands[i].alias) != 0) continue;
        if (redirect) {
            out_fd = open(redirect, O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC));
            if (out_fd < 0) { err("kabuk", redirect); out_fd = 1; return 1; }
        }
        int rc = commands[i].fn(argc, argv);
        if (out_fd != 1) { close(out_fd); out_fd = 1; }
        return rc;
    }
    return run_program(argc, argv, redirect, append, background);
}

/* ================= Satir duzenleyici ================= */

static uint32_t line[LINE_MAX];          /* kod noktalari */
static int      len, cur;
static char     history[HISTORY][LINE_MAX * 2];
static int      hist_count;

static void put_cp(uint32_t cp) {
    char enc[4];
    size_t k = utf8_encode(cp, enc);
    write(1, enc, k);
}

/* Imlecin sagindakileri yeniden ciz ve imleci yerine getir */
static void redraw_from(int from, int old_len) {
    for (int i = from; i < len; i++) put_cp(line[i]);
    if (old_len > len) printf("\033[K");
    if (len - cur > 0) printf("\033[%dD", len - cur);
}

static void set_line(const char *text) {
    if (cur > 0) printf("\033[%dD", cur);
    int old = len;
    len = 0;
    while (*text && len < LINE_MAX - 1) line[len++] = utf8_decode(&text);
    cur = len;
    for (int i = 0; i < len; i++) put_cp(line[i]);
    if (old > len) printf("\033[K");
}

static void line_to_utf8(char *out, size_t n) {
    size_t k = 0;
    for (int i = 0; i < len && k + 4 < n; i++) k += utf8_encode(line[i], out + k);
    out[k] = '\0';
}

static void insert_text(const char *s) {
    int old = len;
    int start = cur;
    while (*s && len < LINE_MAX - 1) {
        uint32_t cp = utf8_decode(&s);
        memmove(&line[cur + 1], &line[cur], (size_t)(len - cur) * sizeof line[0]);
        line[cur++] = cp;
        len++;
    }
    int saved = cur;
    cur = start;
    for (int i = start; i < saved; i++) { put_cp(line[i]); cur++; }
    redraw_from(cur, old);
}

/* Tab: son kelimeyi komut ya da dosya adi olarak tamamla */
static void complete(const char *prompt) {
    char text[LINE_MAX * 4];
    line_to_utf8(text, sizeof text);
    /* imlece kadar olan kismi al */
    char before[LINE_MAX * 4];
    size_t k = 0;
    for (int i = 0; i < cur; i++) k += utf8_encode(line[i], before + k);
    before[k] = '\0';
    char *word = strrchr(before, ' ');
    word = word ? word + 1 : before;
    bool first_word = word == before;

    char dir[FS_PATH_MAX], prefix[FS_NAME_MAX];
    char *slash = strrchr(word, '/');
    if (slash) {
        size_t dl = (size_t)(slash - word);
        if (dl == 0) strncpy_safe(dir, "/", sizeof dir);
        else { memcpy(dir, word, dl); dir[dl] = '\0'; }
        strncpy_safe(prefix, slash + 1, sizeof prefix);
    } else {
        strncpy_safe(dir, first_word ? "/bin" : ".", sizeof dir);
        strncpy_safe(prefix, word, sizeof prefix);
    }
    size_t pl = strlen(prefix);
    char match[FS_NAME_MAX] = "";
    int matches = 0;
    char list[1024] = "";
    size_t list_len = 0;
    #define ADD_MATCH(nm, isdir) do { \
        if (strncmp((nm), prefix, pl) == 0) { \
            if (matches == 0) { strncpy_safe(match, (nm), sizeof match); if (isdir) strncat_safe(match, "/", sizeof match); } \
            else { size_t c = 0; while (match[c] && match[c] == (nm)[c]) c++; match[c] = '\0'; } \
            matches++; \
            list_len += (size_t)snprintf(list + list_len, list_len < sizeof list ? sizeof list - list_len : 0, "%s%s  ", (nm), (isdir) ? "/" : ""); \
        } } while (0)
    if (first_word && !slash)
        for (size_t i = 0; i < COMMAND_COUNT; i++) { ADD_MATCH(commands[i].name, false); ADD_MATCH(commands[i].alias, false); }
    DIR *d = opendir(dir);
    struct dirent *e;
    while (d && (e = readdir(d))) ADD_MATCH(e->d_name, e->d_type == DT_DIR);
    if (d) closedir(d);
    #undef ADD_MATCH
    if (matches == 0) return;
    if (strlen(match) > pl) {
        char add[FS_NAME_MAX + 2];
        strncpy_safe(add, match + pl, sizeof add);
        if (matches == 1 && add[strlen(add) - 1] != '/') strncat_safe(add, " ", sizeof add);
        insert_text(add);
    } else if (matches > 1) {
        printf("\n%s\n%s", list, prompt);
        int saved = cur;
        cur = 0;
        for (int i = 0; i < len; i++) put_cp(line[i]);
        cur = len;
        if (len - saved > 0) printf("\033[%dD", len - saved);
        cur = saved;
    }
    (void)text;
}

/* Bir satir oku. false: klavye yok */
static bool read_line(const char *prompt, char *out, size_t n) {
    len = cur = 0;
    int hist_pos = hist_count;
    printf("%s", prompt);
    for (;;) {
        uint32_t key;
        uint8_t mods;
        if (kbd_getkey(&key, &mods) < 0) return false;
        if (key == KEY_ENTER) { printf("\n"); break; }
        if ((mods & MOD_CTRL) && (key == 'l' || key == 'L')) {      /* Ctrl+L: ekrani temizle */
            printf("\033[2J%s", prompt);
            for (int i = 0; i < len; i++) put_cp(line[i]);
            if (len - cur > 0) printf("\033[%dD", len - cur);
            continue;
        }
        if ((mods & MOD_CTRL) && (key == 'c' || key == 'C')) {      /* Ctrl+C: satiri iptal et */
            printf("^C\n");
            len = cur = 0;
            printf("%s", prompt);
            continue;
        }
        switch (key) {
        case KEY_BACKSPACE:
            if (cur == 0) break;
            memmove(&line[cur - 1], &line[cur], (size_t)(len - cur) * sizeof line[0]);
            cur--; len--;
            printf("\033[D");
            redraw_from(cur, len + 1);
            break;
        case KEY_DELETE:
            if (cur == len) break;
            memmove(&line[cur], &line[cur + 1], (size_t)(len - cur - 1) * sizeof line[0]);
            len--;
            redraw_from(cur, len + 1);
            break;
        case KEY_LEFT:  if (cur > 0) { cur--; printf("\033[D"); } break;
        case KEY_RIGHT: if (cur < len) { put_cp(line[cur]); cur++; } break;
        case KEY_HOME:  if (cur > 0) { printf("\033[%dD", cur); cur = 0; } break;
        case KEY_END:   while (cur < len) { put_cp(line[cur]); cur++; } break;
        case KEY_UP:
            if (hist_pos > 0 && hist_pos > hist_count - HISTORY) set_line(history[--hist_pos % HISTORY]);
            break;
        case KEY_DOWN:
            if (hist_pos < hist_count) { hist_pos++; set_line(hist_pos == hist_count ? "" : history[hist_pos % HISTORY]); }
            break;
        case KEY_TAB:
            complete(prompt);
            break;
        default:
            if (key < 0x20 || key >= KEY_SPECIAL || len >= LINE_MAX - 1) break;
            char enc[5] = { 0 };
            utf8_encode(key, enc);
            insert_text(enc);
        }
    }
    line_to_utf8(out, n);
    if (len && (hist_count == 0 || strcmp(history[(hist_count - 1) % HISTORY], out) != 0))
        strncpy_safe(history[hist_count++ % HISTORY], out, sizeof history[0]);
    return true;
}

int main(void) {
    printf(C_GREEN "PyOs ++ kabuğu" C_RESET " — komutlar için " C_YELLOW "yardım" C_RESET " yazın.\n");
    struct fs_usage u;
    if (fs_usage(&u) < 0) printf(C_YELLOW "Uyarı: disk bağlı değil (%s); dosya komutları çalışmayacak." C_RESET "\n", strerror(errno));
    for (;;) {
        char cwd[FS_PATH_MAX], prompt[FS_PATH_MAX + 64], text[LINE_MAX * 4];
        getcwd(cwd, sizeof cwd);
        snprintf(prompt, sizeof prompt, C_GREEN "pyos" C_RESET ":" C_BLUE "%s" C_RESET " $ ", cwd);
        if (!read_line(prompt, text, sizeof text)) {
            if (getenv("KONSOL")) return 0;         /* terminal penceresi kapandi */
            printf("kabuk: klavye yok\n");
            return 1;
        }
        int rc = execute(text);
        if (rc == -1000) break;
    }
    printf("Kabuktan çıkıldı.\n");
    return 0;
}

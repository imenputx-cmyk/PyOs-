/* exec.c - Diskteki bir programi baslatma.
 *
 * Program dosyasi okunur, argumanlar ve ortam tek bir bloga yazilir ve
 * cekirdekten yeni surec istenir (SYS_SPAWN_ELF). Yeni surec ortami miras
 * alir (ornegin KONSOL: ciktisi ayni terminale gider); PWD ve STDOUT ise
 * yalnizca "extra" ile verilirse gecer. */
#include <pyos.h>

static bool add(char *buf, size_t *len, const char *s) {
    size_t l = strlen(s) + 1;
    if (*len + l > SPAWN_ARGS_MAX - 1) return false;   /* sondaki bos metne yer kalsin */
    memcpy(buf + *len, s, l);
    *len += l;
    return true;
}

static bool overridden(const char *var, char *const extra[]) {
    if (strncmp(var, "PWD=", 4) == 0 || strncmp(var, "STDOUT=", 7) == 0) return true;
    for (int i = 0; extra && extra[i]; i++) {
        const char *eq = strchr(extra[i], '=');
        size_t n = eq ? (size_t)(eq - extra[i]) + 1 : strlen(extra[i]);
        if (strncmp(var, extra[i], n) == 0) return true;
    }
    return false;
}

long spawn_program(const char *path, char *const argv[], char *const extra[]) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -errno;
    struct stat st;
    if (fstat(fd, &st) < 0 || S_ISDIR(st.st_mode) || st.st_size < 64) { close(fd); errno = E_NOEXEC; return -E_NOEXEC; }
    uint8_t *elf = malloc(st.st_size);
    long n = elf ? read(fd, elf, st.st_size) : -1;
    close(fd);
    if (n != (long)st.st_size) { free(elf); errno = E_IO; return -E_IO; }
    if (memcmp(elf, "\x7f" "ELF", 4) != 0) { free(elf); errno = E_NOEXEC; return -E_NOEXEC; }

    /* "ad\0arg1\0...\0" + "\0" + "AD=DEGER\0..." */
    char *args = malloc(SPAWN_ARGS_MAX);
    if (!args) { free(elf); errno = E_NOMEM; return -E_NOMEM; }
    size_t len = 0;
    for (int i = 0; argv && argv[i]; i++)
        if (!add(args, &len, argv[i])) break;
    if (len == 0) add(args, &len, path);
    args[len++] = '\0';
    for (int i = 0; extra && extra[i]; i++) add(args, &len, extra[i]);
    for (char **e = environ; e && *e; e++)
        if (!overridden(*e, extra)) add(args, &len, *e);

    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    struct spawn_req req = { (uint64_t)base, strlen(base), (uint64_t)elf, (uint64_t)st.st_size, (uint64_t)args, len };
    long pid = spawn_elf(&req);
    free(elf);
    free(args);
    if (pid < 0) errno = (int)-pid;
    return pid;
}

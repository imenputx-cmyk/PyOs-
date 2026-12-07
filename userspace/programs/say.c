/* say - Dosyalardaki satir, kelime, karakter ve bayt sayisini yazar (Unix'teki wc gibi).
 * Kullanim: say dosya [dosya...]   (dosya verilmezse klavyeden okur, bos satirda biter) */
#include <pyos.h>

struct counts { long lines, words, chars, bytes; };

static void count(const char *buf, long n, struct counts *c, bool *in_word) {
    for (long i = 0; i < n; i++) {
        unsigned char ch = (unsigned char)buf[i];
        c->bytes++;
        if ((ch & 0xC0) != 0x80) c->chars++;      /* UTF-8 devam baytlari harf sayilmaz */
        if (ch == '\n') c->lines++;
        bool space = ch == ' ' || ch == '\n' || ch == '\t' || ch == '\r';
        if (!space && !*in_word) c->words++;
        *in_word = !space;
    }
}

static void show(const struct counts *c, const char *name) {
    printf("%7ld satır %7ld kelime %7ld harf %8ld bayt  %s\n", c->lines, c->words, c->chars, c->bytes, name);
}

int main(int argc, char **argv) {
    static char buf[16 * 1024];
    struct counts total = { 0 };
    int failed = 0;

    if (argc < 2) {                               /* klavyeden: bos satira kadar */
        struct counts c = { 0 };
        bool in_word = false;
        long n;
        while ((n = read(0, buf, sizeof buf)) > 1) count(buf, n, &c, &in_word);
        show(&c, "(klavye)");
        return 0;
    }
    for (int i = 1; i < argc; i++) {
        int fd = open(argv[i], O_RDONLY);
        if (fd < 0) { printf("say: %s: %s\n", argv[i], strerror(errno)); failed = 1; continue; }
        struct counts c = { 0 };
        bool in_word = false;
        long n;
        while ((n = read(fd, buf, sizeof buf)) > 0) count(buf, n, &c, &in_word);
        close(fd);
        if (n < 0) { printf("say: %s: %s\n", argv[i], strerror(errno)); failed = 1; continue; }
        show(&c, argv[i]);
        total.lines += c.lines; total.words += c.words; total.chars += c.chars; total.bytes += c.bytes;
    }
    if (argc > 2) show(&total, "toplam");
    return failed;
}

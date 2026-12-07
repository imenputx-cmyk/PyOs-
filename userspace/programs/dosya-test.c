/* dosya-test - Dosya sistemini dener: olustur, yaz, oku, klasor, yeniden adlandir, sil.
 * Her adimin sonucunu yazar; en sonda "dosya-test: N/N gecti" der. */
#include <pyos.h>

static int passed, total;

static void check(bool ok, const char *what) {
    total++;
    if (ok) passed++;
    else printf("  HATA: %s (errno %d: %s)\n", what, errno, strerror(errno));
}

static long write_all(const char *path, const void *data, size_t n, int flags) {
    int fd = open(path, O_WRONLY | O_CREAT | flags);
    if (fd < 0) return -1;
    long w = write(fd, data, n);
    close(fd);
    return w;
}

static long read_all(const char *path, void *buf, size_t n) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    long r = read(fd, buf, n);
    close(fd);
    return r;
}

int main(void) {
    char buf[512];
    long t0 = uptime_ms();

    /* 1) Var olan dosyayi oku (Linux'ta mtools ile yazildi) */
    long n = read_all("/oku-beni.txt", buf, sizeof buf - 1);
    check(n > 20 && memcmp(buf, "PyOs ++", 7) == 0, "oku-beni.txt okunamadı");

    /* 2) Uzun ve Turkce adli klasor ve dosya */
    mkdir("/deneme", 0);
    check(mkdir("/deneme/Türkçe Klasör Adı", 0) == 0, "klasör oluşturma");
    const char *text = "Merhaba dünya! Ğüşiöç ĞÜŞİÖÇ\n";
    check(write_all("/deneme/Türkçe Klasör Adı/çok uzun bir dosya adı.txt", text, strlen(text), O_TRUNC) == (long)strlen(text), "yazma");
    n = read_all("/deneme/Türkçe Klasör Adı/çok uzun bir dosya adı.txt", buf, sizeof buf);
    check(n == (long)strlen(text) && memcmp(buf, text, (size_t)n) == 0, "geri okuma");

    /* 3) Goreli yol ve calisma klasoru */
    check(chdir("/deneme/Türkçe Klasör Adı") == 0, "chdir");
    getcwd(buf, sizeof buf);
    check(strcmp(buf, "/deneme/Türkçe Klasör Adı") == 0, "getcwd");
    n = read_all("../Türkçe Klasör Adı/./ÇOK UZUN BIR DOSYA ADI.TXT", buf, sizeof buf);
    check(n < 0, "ASCII dışı harflerde büyük/küçük harf ayrımı olmalı");
    n = read_all("çok uzun bir dosya adı.txt", buf, sizeof buf);
    check(n == (long)strlen(text), "göreli yol");

    /* 4) Buyuk dosya: 300 KiB, desenli (birden cok kume ve 64 KiB'den buyuk aktarim) */
    size_t big = 300 * 1024 + 123;
    uint8_t *data = malloc(big), *back = malloc(big);
    check(data && back, "malloc");
    for (size_t i = 0; i < big; i++) data[i] = (uint8_t)(i * 7 + i / 1000);
    check(write_all("/deneme/büyük.bin", data, big, O_TRUNC) == (long)big, "büyük dosya yazma");
    memset(back, 0, big);
    check(read_all("/deneme/büyük.bin", back, big) == (long)big && memcmp(data, back, big) == 0, "büyük dosya doğrulama");

    /* 5) Ortadan degistirme, sona ekleme, lseek */
    int fd = open("/deneme/büyük.bin", O_RDWR);
    check(lseek(fd, 70000, SEEK_SET) == 70000 && write(fd, "ORTA", 4) == 4, "ortaya yazma");
    memcpy(data + 70000, "ORTA", 4);
    check(lseek(fd, 0, SEEK_END) == (long)big, "lseek sona");
    close(fd);
    check(write_all("/deneme/büyük.bin", "SON", 3, O_APPEND) == 3, "sona ekleme");
    struct stat st;
    check(stat("/deneme/büyük.bin", &st) == 0 && st.st_size == big + 3 && !S_ISDIR(st.st_mode), "stat boyutu");
    check(read_all("/deneme/büyük.bin", back, big) == (long)big && memcmp(data, back, big) == 0, "değişiklik sonrası doğrulama");

    /* 6) Kisaltma */
    fd = open("/deneme/büyük.bin", O_RDWR);
    check(ftruncate(fd, 5000) == 0, "ftruncate");
    close(fd);
    check(stat("/deneme/büyük.bin", &st) == 0 && st.st_size == 5000, "kısaltılmış boyut");

    /* 7) Klasor listesi: 40 dosya (klasor birden cok kumeye buyur) */
    for (int i = 0; i < 40; i++) {
        char name[64];
        snprintf(name, sizeof name, "/deneme/dosya numarası %d.txt", i);
        write_all(name, name, strlen(name), O_TRUNC);
    }
    DIR *d = opendir("/deneme");
    int count = 0;
    struct dirent *e;
    while (d && (e = readdir(d))) count++;
    if (d) closedir(d);
    check(count == 42, "klasör listesi (42 girdi bekleniyordu)");

    /* 8) Yeniden adlandirma ve tasima */
    check(rename("/deneme/dosya numarası 0.txt", "/deneme/Türkçe Klasör Adı/taşındı.txt") == 0, "taşıma");
    check(stat("/deneme/dosya numarası 0.txt", &st) < 0 && errno == E_NOENT, "eski ad gitti");
    check(rename("/deneme/dosya numarası 1.txt", "/deneme/DOSYA NUMARASI 1.txt") == 0, "büyük/küçük harf değişimi");
    d = opendir("/deneme");
    bool found = false;
    while (d && (e = readdir(d))) if (strcmp(e->d_name, "DOSYA NUMARASI 1.txt") == 0) found = true;
    if (d) closedir(d);
    check(found, "yeni ad listede");
    check(rename("/deneme/Türkçe Klasör Adı", "/deneme/yeni klasör") == 0, "klasör yeniden adlandırma");
    check(chdir("/deneme/yeni klasör/..") == 0, "taşınan klasörde ..");

    /* 9) Hatalar */
    check(mkdir("/deneme", 0) < 0 && errno == E_EXIST, "var olan klasör");
    check(rmdir("/deneme") < 0 && errno == E_NOTEMPTY, "dolu klasör silinemez");
    check(open("/yok/dosya.txt", O_WRONLY | O_CREAT) < 0 && errno == E_NOENT, "olmayan klasörde oluşturma");
    check(unlink("/hiç-yok.txt") < 0 && errno == E_NOENT, "olmayanı silme");

    /* 10) Temizlik: hepsini sil (bos alan geri gelmeli) */
    struct fs_usage before, after;
    fs_usage(&before);
    for (int i = 2; i < 40; i++) {
        char name[64];
        snprintf(name, sizeof name, "/deneme/dosya numarası %d.txt", i);
        unlink(name);
    }
    check(unlink("/deneme/DOSYA NUMARASI 1.txt") == 0, "silme");
    check(unlink("/deneme/büyük.bin") == 0, "büyük dosyayı silme");
    check(unlink("/deneme/yeni klasör/taşındı.txt") == 0 && unlink("/deneme/yeni klasör/çok uzun bir dosya adı.txt") == 0, "dosyaları silme");
    check(rmdir("/deneme/yeni klasör") == 0 && rmdir("/deneme") == 0, "klasörleri silme");
    fs_usage(&after);
    check(after.free > before.free, "boş alan geri geldi");
    printf("  boş alan: %lu -> %lu KiB\n", (unsigned long)(before.free / 1024), (unsigned long)(after.free / 1024));

    printf("dosya-test: %d/%d geçti (%ld ms)\n", passed, total, uptime_ms() - t0);
    return passed == total ? 0 : 1;
}

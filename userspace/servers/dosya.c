/* dosya - FAT32 dosya sistemi sunucusu. Kullanici alaninda calisir!
 *
 * FAT32'nin temel fikri:
 *  - Disk "kume"lere (cluster) bolunur; bir kume birkac sektordur (ornegin 4 KiB).
 *  - FAT (File Allocation Table) adli tablo her kume icin "bu dosyanin bir
 *    sonraki kumesi hangisi" bilgisini tutar. Bir dosya = bir kume zinciri.
 *  - Klasorler de birer dosyadir: icleri 32 baytlik girdilerden olusur
 *    (ad, ozellik, ilk kume, boyut, tarih).
 *  - 8+3 karakterden uzun ya da Turkce karakterli adlar, asil girdinin onune
 *    konan "uzun ad" (LFN) girdilerinde UTF-16 olarak saklanir.
 *
 * Disk ile "disk0" servisi (ahci surucusu) uzerinden konusuruz; programlar
 * bize pyos/fs.h'deki mesajlarla ulasir.
 *
 * Birden fazla disk: her disk icin ayri bir dosya sunucusu calisir.
 * "dosya" -> disk0 (kok klasor "/"), "dosya disk1" -> disk1, "dosya1" adiyla
 * kaydolur; kutuphane "/disk1/..." yollarini ona gonderir. */
#include <pyos.h>
#include <pyos/block.h>
#include <pyos/fs.h>
#include <pyos/time.h>
#include <utf8.h>

#define SECTOR       512
#define EOC          0x0FFFFFF8u      /* zincirin sonu (>= bu deger) */
#define FAT_MASK     0x0FFFFFFFu
#define ATTR_RO      0x01
#define ATTR_HIDDEN  0x02
#define ATTR_SYSTEM  0x04
#define ATTR_VOLUME  0x08
#define ATTR_DIR     0x10
#define ATTR_ARCHIVE 0x20
#define ATTR_LFN     0x0F

struct dirent83 {
    uint8_t  name[11];
    uint8_t  attr;
    uint8_t  ntres;              /* 0x08: ad kucuk harf, 0x10: uzanti kucuk harf */
    uint8_t  ctime_tenth;
    uint16_t ctime, cdate, adate, clus_hi, mtime, mdate, clus_lo;
    uint32_t size;
} __attribute__((packed));

struct lfn_entry {
    uint8_t  ord;                /* sira; 0x40: son parca (diskte ilk gelen) */
    uint16_t n1[5];
    uint8_t  attr;               /* her zaman 0x0F */
    uint8_t  type;
    uint8_t  sum;                /* kisa adin saglama toplami */
    uint16_t n2[6];
    uint16_t zero;
    uint16_t n3[2];
} __attribute__((packed));

/* ================= Disk erisimi ================= */

static int      disk = -1;
static int      disk_no;              /* kacinci disk (0: disk0) */
static char     disk_name[8] = "disk0", my_name[16] = "dosya";
static uint8_t *dbuf;                 /* surucuyle paylasilan 64 KiB */
static int      dbuf_handle = -1;

static int disk_connect(void) {
    if (disk >= 0) { handle_close(disk); disk = -1; }
    disk = name_wait(disk_name, 5000);
    if (disk < 0) return disk;
    if (dbuf_handle < 0) {
        dbuf_handle = mem_create(BLK_MAX_SECTORS * SECTOR, 0);
        if (dbuf_handle < 0) return dbuf_handle;
        dbuf = mem_map(dbuf_handle);
        if ((long)dbuf < 0) return (int)(long)dbuf;
    }
    /* Tamponu her baglantida yeniden ver (tutamak kopyalanarak gider, bizdeki kalir). */
    struct ipc_msg m, r;
    msg_init(&m, BLK_ATTACH);
    m.cap = dbuf_handle;
    m.arg[BLK_ARG_DISK] = disk_no;
    int err = ipc_call(disk, &m, &r);
    return err ? err : (int)r.arg[0];
}

/* Tek istek (en fazla 128 sektor, veri dbuf'ta). Surucu yeniden baslatildiysa bir kez yeniden baglan. */
static int disk_io(uint32_t type, uint64_t lba, uint32_t count) {
    for (int attempt = 0; attempt < 2; attempt++) {
        struct ipc_msg m, r;
        msg_init(&m, type);
        m.arg[0] = (int64_t)lba; m.arg[1] = count; m.arg[2] = 0;
        m.arg[BLK_ARG_DISK] = disk_no;
        int err = ipc_call(disk, &m, &r);
        if (!err && r.arg[0] != -E_BADF) return r.arg[0] < 0 ? (int)r.arg[0] : 0;
        if (attempt == 0) {
            printf("dosya: disk sürücüsüyle bağlantı koptu, yeniden bağlanılıyor...\n");
            if (disk_connect() < 0) return -E_IO;
        }
    }
    return -E_IO;
}

static int disk_read(uint64_t lba, uint32_t count, void *dst) {
    uint8_t *d = dst;
    while (count) {
        uint32_t n = count < BLK_MAX_SECTORS ? count : BLK_MAX_SECTORS;
        int err = disk_io(BLK_READ, lba, n);
        if (err) return err;
        memcpy(d, dbuf, n * SECTOR);
        d += n * SECTOR; lba += n; count -= n;
    }
    return 0;
}

static int disk_write(uint64_t lba, uint32_t count, const void *src) {
    const uint8_t *s = src;
    while (count) {
        uint32_t n = count < BLK_MAX_SECTORS ? count : BLK_MAX_SECTORS;
        memcpy(dbuf, s, n * SECTOR);
        int err = disk_io(BLK_WRITE, lba, n);
        if (err) return err;
        s += n * SECTOR; lba += n; count -= n;
    }
    return 0;
}

/* ================= Sektor onbellegi (FAT ve klasorler icin) =================
 * Dogrudan eslemeli: sektor N her zaman N % CACHE_N yuvasina gider. Degisen
 * sektorler "kirli" isaretlenir ve istek bitince (cevaptan once) diske yazilir:
 * bir dosyaya 64 kume eklemek ayni FAT sektorunu 64 kez degil, bir kez yazar.
 * Program cevabi aldiginda veri diskte olur. */

#define CACHE_N 512
static struct { uint64_t lba; bool valid, dirty; uint8_t data[SECTOR]; } cache[CACHE_N];
static int dirty_count;

static int disk_write(uint64_t lba, uint32_t count, const void *src);

static uint8_t *cache_get(uint64_t lba) {
    unsigned slot = (unsigned)(lba % CACHE_N);
    if (!cache[slot].valid || cache[slot].lba != lba) {
        if (cache[slot].valid && cache[slot].dirty) {         /* yer acmadan once diske yaz */
            if (disk_write(cache[slot].lba, 1, cache[slot].data) < 0) return NULL;
            cache[slot].dirty = false; dirty_count--;
        }
        if (disk_read(lba, 1, cache[slot].data) < 0) { cache[slot].valid = false; return NULL; }
        cache[slot].lba = lba;
        cache[slot].valid = true;
    }
    return cache[slot].data;
}

static int cache_flush(uint64_t lba) {         /* cache_get ile alinip degistirilmis sektor: kirli */
    unsigned slot = (unsigned)(lba % CACHE_N);
    if (!cache[slot].valid || cache[slot].lba != lba) return -E_IO;
    if (!cache[slot].dirty) { cache[slot].dirty = true; dirty_count++; }
    return 0;
}

static int cache_sync(void) {                  /* kirli sektorleri diske yaz */
    int err = 0;
    for (unsigned i = 0; i < CACHE_N && dirty_count > 0; i++) {
        if (!cache[i].valid || !cache[i].dirty) continue;
        if (disk_write(cache[i].lba, 1, cache[i].data) < 0) err = -E_IO;
        cache[i].dirty = false; dirty_count--;
    }
    return err;
}

static void cache_forget(uint64_t lba, uint32_t count) {   /* veri dogrudan yazildi: eskisini unut */
    for (uint32_t i = 0; i < count && i < CACHE_N; i++) {
        unsigned slot = (unsigned)((lba + i) % CACHE_N);
        if (cache[slot].lba == lba + i) {
            if (cache[slot].valid && cache[slot].dirty) dirty_count--;
            cache[slot].valid = cache[slot].dirty = false;
        }
    }
    if (count > CACHE_N) for (unsigned s = 0; s < CACHE_N; s++)
        if (cache[s].lba >= lba && cache[s].lba < lba + count) {
            if (cache[s].valid && cache[s].dirty) dirty_count--;
            cache[s].valid = cache[s].dirty = false;
        }
}

/* ================= FAT32 yapisi ================= */

static uint64_t part_lba;             /* bolumun diskteki baslangici */
static uint32_t sec_per_clus, reserved, nfats, fat_size, root_clus, fsinfo_sec;
static uint32_t total_clusters, cluster_bytes;
static uint64_t data_lba;
static uint32_t free_count, next_free;
static char     volume_label[12];
static uint8_t  zero_sector[SECTOR];
static uint8_t  iobuf[BLK_MAX_SECTORS * SECTOR];   /* dosya verisi icin gecici tampon */

static inline uint64_t cluster_lba(uint32_t c) { return data_lba + (uint64_t)(c - 2) * sec_per_clus; }
static inline bool     valid_cluster(uint32_t c) { return c >= 2 && c < total_clusters + 2; }

static uint32_t fat_get(uint32_t c) {
    uint64_t off = (uint64_t)c * 4;
    uint8_t *s = cache_get(part_lba + reserved + off / SECTOR);
    if (!s) return 0xFFFFFFFF;                     /* okuma hatasi: "zincir sonu" gibi davran */
    uint32_t v;
    memcpy(&v, s + off % SECTOR, 4);
    return v & FAT_MASK;
}

static int fat_set(uint32_t c, uint32_t value) {
    uint64_t off = (uint64_t)c * 4;
    for (uint32_t i = 0; i < nfats; i++) {         /* her FAT kopyasini guncelle */
        uint64_t lba = part_lba + reserved + (uint64_t)i * fat_size + off / SECTOR;
        uint8_t *s = cache_get(lba);
        if (!s) return -E_IO;
        uint32_t old;
        memcpy(&old, s + off % SECTOR, 4);
        uint32_t v = (old & ~FAT_MASK) | (value & FAT_MASK);   /* ust 4 bit ayrilmis: koru */
        memcpy(s + off % SECTOR, &v, 4);
        if (cache_flush(lba) < 0) return -E_IO;
    }
    return 0;
}

static int write_fsinfo(void) {
    if (!fsinfo_sec || fsinfo_sec == 0xFFFF) return 0;
    uint64_t lba = part_lba + fsinfo_sec;
    uint8_t *s = cache_get(lba);
    if (!s) return -E_IO;
    memcpy(s + 488, &free_count, 4);
    memcpy(s + 492, &next_free, 4);
    return cache_flush(lba);
}

/* Bos bir kume bul, zincir sonu olarak isaretle; prev verilmisse ona bagla. */
static uint32_t alloc_cluster(uint32_t prev, bool zero) {
    if (free_count == 0) return 0;
    uint32_t start = valid_cluster(next_free) ? next_free : 2;
    uint32_t c = start;
    for (uint32_t n = 0; n < total_clusters; n++) {
        if (fat_get(c) == 0) {
            if (fat_set(c, EOC) < 0) return 0;
            if (prev && fat_set(prev, c) < 0) return 0;
            free_count--;
            next_free = c + 1;
            if (zero) {
                for (uint32_t i = 0; i < sec_per_clus; i++) {
                    uint64_t lba = cluster_lba(c) + i;
                    uint8_t *s = cache_get(lba);
                    if (s) { memset(s, 0, SECTOR); cache_flush(lba); }
                    else disk_write(lba, 1, zero_sector);
                }
            }
            return c;
        }
        if (++c >= total_clusters + 2) c = 2;
    }
    free_count = 0;
    return 0;
}

static void free_chain(uint32_t c) {
    while (valid_cluster(c)) {
        uint32_t next = fat_get(c);
        fat_set(c, 0);
        free_count++;
        if (c < next_free) next_free = c;
        c = next;
    }
}

/* ================= Tarih ================= */

static void fat_now_raw(uint16_t *date, uint16_t *time) {
    struct civil_time c;
    unix_to_civil(time_now() + TIMEZONE_OFFSET, &c);
    if (c.year < 1980) c.year = 1980;
    *date = (uint16_t)(((c.year - 1980) << 9) | (c.month << 5) | c.day);
    *time = (uint16_t)((c.hour << 11) | (c.minute << 5) | (c.second / 2));
}

/* Paketli yapinin alanlarina isaretci vermemek icin makro */
#define fat_now(datep, timep) do { uint16_t d_, t_; fat_now_raw(&d_, &t_); *(datep) = d_; *(timep) = t_; } while (0)

static int64_t fat_to_unix(uint16_t date, uint16_t time) {
    if (!date) return 0;
    struct civil_time c = { 1980 + (date >> 9), (date >> 5) & 15, date & 31,
                            time >> 11, (time >> 5) & 63, (time & 31) * 2 };
    if (c.month < 1) c.month = 1;
    if (c.day < 1) c.day = 1;
    return civil_to_unix(&c) - TIMEZONE_OFFSET;
}

/* ================= Klasorler ================= */

/* Bir dosya ya da klasorun bilgisi ve klasordeki yeri */
struct node {
    bool     is_root;
    uint32_t first;               /* ilk kume (0: bos dosya) */
    uint32_t size;
    uint8_t  attr;
    int64_t  mtime;
    uint32_t parent;              /* bulundugu klasorun ilk kumesi */
    uint32_t ent_clus, ent_idx;   /* kisa ad girdisinin yeri */
    uint32_t start_clus, start_idx; /* ilk LFN girdisinin yeri (yoksa kisa adin kendisi) */
    uint32_t slots;               /* LFN + kisa ad = kac girdi */
    char     name[FS_NAME_MAX];
};

static inline uint32_t entries_per_cluster(void) { return cluster_bytes / 32; }

/* Klasor kumesindeki i. girdinin bellekteki yeri (onbellekte). */
static struct dirent83 *entry_ptr(uint32_t clus, uint32_t idx, uint64_t *lba_out) {
    uint64_t lba = cluster_lba(clus) + (idx * 32) / SECTOR;
    uint8_t *s = cache_get(lba);
    if (!s) return NULL;
    if (lba_out) *lba_out = lba;
    return (struct dirent83 *)(s + (idx * 32) % SECTOR);
}

static uint8_t short_checksum(const uint8_t name[11]) {
    uint8_t sum = 0;
    for (int i = 0; i < 11; i++) sum = (uint8_t)(((sum & 1) << 7) + (sum >> 1) + name[i]);
    return sum;
}

static void short_to_text(const struct dirent83 *e, char *out) {
    int n = 0;
    for (int i = 0; i < 8 && e->name[i] != ' '; i++) {
        char ch = (char)e->name[i];
        if (i == 0 && (uint8_t)ch == 0x05) ch = (char)0xE5;
        if ((e->ntres & 0x08) && ch >= 'A' && ch <= 'Z') ch += 32;
        out[n++] = ch;
    }
    if (e->name[8] != ' ') {
        out[n++] = '.';
        for (int i = 8; i < 11 && e->name[i] != ' '; i++) {
            char ch = (char)e->name[i];
            if ((e->ntres & 0x10) && ch >= 'A' && ch <= 'Z') ch += 32;
            out[n++] = ch;
        }
    }
    out[n] = '\0';
}

/* Klasor icinde sirayla gezinme */
struct dir_iter {
    uint32_t clus, idx;
    uint16_t lfn[260];
    int      lfn_parts;           /* beklenen LFN parca sayisi (0: yok) */
    uint8_t  lfn_sum;
    uint32_t lfn_clus, lfn_idx, lfn_count;
};

static void iter_start(struct dir_iter *it, uint32_t dir_first) {
    memset(it, 0, sizeof *it);
    it->clus = dir_first;
}

static bool iter_advance(struct dir_iter *it) {
    if (++it->idx < entries_per_cluster()) return true;
    uint32_t next = fat_get(it->clus);
    if (!valid_cluster(next)) return false;
    it->clus = next;
    it->idx = 0;
    return true;
}

static void lfn_to_utf8(const uint16_t *u, char *out, size_t max) {
    size_t n = 0;
    for (int i = 0; i < 260 && u[i] && u[i] != 0xFFFF; i++) {
        char tmp[4];
        size_t k = utf8_encode(u[i], tmp);
        if (n + k >= max) break;
        memcpy(out + n, tmp, k);
        n += k;
    }
    out[n] = '\0';
}

/* Siradaki gecerli girdi: 1 bulundu, 0 klasor bitti, <0 hata */
static int iter_next(struct dir_iter *it, struct node *out) {
    if (!valid_cluster(it->clus)) return 0;
    for (;;) {
        struct dirent83 *e = entry_ptr(it->clus, it->idx, NULL);
        if (!e) return -E_IO;
        if (e->name[0] == 0x00) return 0;                      /* klasorun sonu */
        uint32_t clus = it->clus, idx = it->idx;
        if (e->name[0] == 0xE5) {                              /* silinmis */
            it->lfn_parts = 0;
        } else if (e->attr == ATTR_LFN) {
            struct lfn_entry *l = (struct lfn_entry *)e;
            int ord = l->ord & 0x1F;
            if (l->ord & 0x40) {                               /* uzun adin ilk girdisi */
                memset(it->lfn, 0, sizeof it->lfn);
                it->lfn_parts = ord;
                it->lfn_sum = l->sum;
                it->lfn_clus = clus; it->lfn_idx = idx; it->lfn_count = 0;
            }
            if (it->lfn_parts && ord >= 1 && ord <= 20 && l->sum == it->lfn_sum) {
                uint16_t *dst = it->lfn + (ord - 1) * 13;
                memcpy(dst, l->n1, 10); memcpy(dst + 5, l->n2, 12); memcpy(dst + 11, l->n3, 4);
                it->lfn_count++;
            } else {
                it->lfn_parts = 0;
            }
        } else if (!(e->attr & ATTR_VOLUME)) {
            memset(out, 0, sizeof *out);
            if (it->lfn_parts && it->lfn_count == (uint32_t)it->lfn_parts && short_checksum(e->name) == it->lfn_sum) {
                lfn_to_utf8(it->lfn, out->name, sizeof out->name);
                out->start_clus = it->lfn_clus; out->start_idx = it->lfn_idx;
                out->slots = it->lfn_count + 1;
            } else {
                short_to_text(e, out->name);
                out->start_clus = clus; out->start_idx = idx;
                out->slots = 1;
            }
            out->first = (uint32_t)e->clus_hi << 16 | e->clus_lo;
            out->size = e->size;
            out->attr = e->attr;
            out->mtime = fat_to_unix(e->mdate, e->mtime);
            out->ent_clus = clus; out->ent_idx = idx;
            it->lfn_parts = 0;
            if (!iter_advance(it)) it->clus = 0;
            return 1;
        } else {
            it->lfn_parts = 0;                                 /* birim etiketi */
        }
        if (!iter_advance(it)) { it->clus = 0; return 0; }
    }
}

/* Adlari karsilastir: FAT'te ASCII harflerde buyuk/kucuk ayrimi yoktur. */
static bool name_equal(const char *a, const char *b) {
    for (;; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return false;
        if (!x) return true;
    }
}

static int dir_find(uint32_t dir_first, const char *name, struct node *out) {
    struct dir_iter it;
    iter_start(&it, dir_first);
    int r;
    while ((r = iter_next(&it, out)) > 0) {
        if (name_equal(out->name, name)) { out->parent = dir_first; return 0; }
    }
    return r < 0 ? r : -E_NOENT;
}

static void root_node(struct node *n) {
    memset(n, 0, sizeof *n);
    n->is_root = true;
    n->first = root_clus;
    n->attr = ATTR_DIR;
    strncpy_safe(n->name, "/", sizeof n->name);
}

/* Mutlak yolu coz. parent verilirse son parcanin bulundugu klasor de doner (olusturmak icin). */
static int lookup(const char *path, struct node *out, struct node *parent, const char **last) {
    struct node cur;
    root_node(&cur);
    if (parent) *parent = cur;
    if (last) *last = "";
    const char *p = path;
    while (*p == '/') p++;
    while (*p) {
        const char *end = strchr(p, '/');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        char comp[FS_NAME_MAX];
        if (len >= sizeof comp) return -E_NAMETOOLONG;
        memcpy(comp, p, len);
        comp[len] = '\0';
        if (!(cur.attr & ATTR_DIR)) return -E_NOTDIR;
        if (parent) *parent = cur;
        if (last) *last = p;
        struct node next;
        int r = dir_find(cur.first ? cur.first : root_clus, comp, &next);
        p += len;
        while (*p == '/') p++;
        if (r < 0) {
            if (*p && last) *last = NULL;                      /* eksik olan ara klasor: olusturulamaz */
            return r;
        }
        if (!next.first && (next.attr & ATTR_DIR)) { root_node(&next); }   /* ".." -> kok */
        cur = next;
    }
    *out = cur;
    return 0;
}

/* --- Yeni girdi olusturma --- */

static bool short_name_exists(uint32_t dir, const uint8_t name[11]) {
    struct dir_iter it;
    iter_start(&it, dir);
    struct node n;
    while (iter_next(&it, &n) > 0) {
        struct dirent83 *e = entry_ptr(n.ent_clus, n.ent_idx, NULL);
        if (e && memcmp(e->name, name, 11) == 0) return true;
    }
    return false;
}

/* Uzun addan 8+3 kisa ad uret: "Notlarım.txt" -> "NOTLAR~1TXT" */
static void make_short_name(uint32_t dir, const char *name, uint8_t out[11]) {
    memset(out, ' ', 11);
    const char *dot = strrchr(name, '.');
    if (dot == name) dot = NULL;
    char base[9]; int bn = 0;
    for (const char *s = name; *s && s != dot && bn < 8; s++) {
        unsigned char ch = (unsigned char)*s;
        if (ch >= 0x80) { if ((ch & 0xC0) == 0xC0) base[bn++] = '_'; continue; }   /* ASCII disi */
        if (ch == ' ' || ch == '.') continue;
        if (ch >= 'a' && ch <= 'z') ch -= 32;
        if (!((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || strchr("!#$%&'()-@^_`{}~", ch))) ch = '_';
        base[bn++] = (char)ch;
    }
    if (bn == 0) base[bn++] = '_';
    int en = 0;
    if (dot) for (const char *s = dot + 1; *s && en < 3; s++) {
        unsigned char ch = (unsigned char)*s;
        if (ch >= 0x80) { if ((ch & 0xC0) == 0xC0) out[8 + en++] = '_'; continue; }
        if (ch >= 'a' && ch <= 'z') ch -= 32;
        if (!((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9'))) ch = '_';
        out[8 + en++] = ch;
    }
    for (int n = 1; n < 1000000; n++) {
        char tail[8];
        int tl = snprintf(tail, sizeof tail, "~%d", n);
        int keep = bn < 8 - tl ? bn : 8 - tl;
        memset(out, ' ', 8);
        memcpy(out, base, (size_t)keep);
        memcpy(out + keep, tail, (size_t)tl);
        if (!short_name_exists(dir, out)) return;
    }
}

/* Klasorde art arda "count" bos yer bul; yoksa klasoru bir kume buyut. */
static int find_free_slots(uint32_t dir, uint32_t count, uint32_t *clus_out, uint32_t *idx_out) {
    uint32_t clus = dir, idx = 0, run = 0, run_clus = 0, run_idx = 0;
    for (;;) {
        struct dirent83 *e = entry_ptr(clus, idx, NULL);
        if (!e) return -E_IO;
        if (e->name[0] == 0x00 || e->name[0] == 0xE5) {
            if (run == 0) { run_clus = clus; run_idx = idx; }
            if (++run == count) { *clus_out = run_clus; *idx_out = run_idx; return 0; }
        } else {
            run = 0;
        }
        if (++idx >= entries_per_cluster()) {
            uint32_t next = fat_get(clus);
            if (!valid_cluster(next)) {
                next = alloc_cluster(clus, true);          /* klasoru buyut (sifirlanmis) */
                if (!next) return -E_NOSPC;
            }
            clus = next;
            idx = 0;
        }
    }
}

/* Girdi yerini bir ileri tasi (kume zincirini izleyerek) */
static void slot_advance(uint32_t *clus, uint32_t *idx) {
    if (++*idx >= entries_per_cluster()) { *clus = fat_get(*clus); *idx = 0; }
}

static int create_entry(struct node *parent, const char *name, uint8_t attr, uint32_t first, uint32_t size,
                        struct node *out) {
    uint32_t dir = parent->first ? parent->first : root_clus;
    /* UTF-8 -> UTF-16 (uzun ad) */
    uint16_t u16[256];
    int ulen = 0;
    for (const char *s = name; *s; ) {
        if (ulen >= 255) return -E_NAMETOOLONG;
        uint32_t cp = utf8_decode(&s);
        u16[ulen++] = cp > 0xFFFF ? '_' : (uint16_t)cp;
    }
    if (ulen == 0) return -E_INVAL;
    uint8_t sname[11];
    make_short_name(dir, name, sname);
    uint32_t lfn_count = (uint32_t)(ulen + 12) / 13;
    uint32_t clus, idx;
    int r = find_free_slots(dir, lfn_count + 1, &clus, &idx);
    if (r < 0) return r;

    memset(out, 0, sizeof *out);
    out->start_clus = clus; out->start_idx = idx; out->slots = lfn_count + 1;
    uint8_t sum = short_checksum(sname);
    for (uint32_t k = 0; k < lfn_count; k++) {
        uint32_t ord = lfn_count - k;                  /* diskte once son parca gelir */
        uint64_t lba;
        struct lfn_entry *l = (struct lfn_entry *)entry_ptr(clus, idx, &lba);
        if (!l) return -E_IO;
        uint16_t part[13];
        for (int i = 0; i < 13; i++) {
            int pos = (int)(ord - 1) * 13 + i;
            part[i] = pos < ulen ? u16[pos] : pos == ulen ? 0x0000 : 0xFFFF;
        }
        memset(l, 0, sizeof *l);
        l->ord = (uint8_t)(ord | (k == 0 ? 0x40 : 0));
        memcpy(l->n1, part, 10); memcpy(l->n2, part + 5, 12); memcpy(l->n3, part + 11, 4);
        l->attr = ATTR_LFN;
        l->sum = sum;
        if (cache_flush(lba) < 0) return -E_IO;
        slot_advance(&clus, &idx);
    }
    uint64_t lba;
    struct dirent83 *e = entry_ptr(clus, idx, &lba);
    if (!e) return -E_IO;
    memset(e, 0, sizeof *e);
    memcpy(e->name, sname, 11);
    e->attr = attr;
    fat_now(&e->cdate, &e->ctime);
    e->mdate = e->adate = e->cdate;
    e->mtime = e->ctime;
    e->clus_hi = (uint16_t)(first >> 16);
    e->clus_lo = (uint16_t)first;
    e->size = size;
    if (cache_flush(lba) < 0) return -E_IO;

    out->ent_clus = clus; out->ent_idx = idx;
    out->first = first; out->size = size; out->attr = attr;
    out->parent = dir;
    out->mtime = time_now();
    strncpy_safe(out->name, name, sizeof out->name);
    return 0;
}

static int delete_entries(const struct node *n) {
    uint32_t clus = n->start_clus, idx = n->start_idx;
    for (uint32_t k = 0; k < n->slots; k++) {
        uint64_t lba;
        struct dirent83 *e = entry_ptr(clus, idx, &lba);
        if (!e) return -E_IO;
        e->name[0] = 0xE5;
        if (cache_flush(lba) < 0) return -E_IO;
        slot_advance(&clus, &idx);
    }
    return 0;
}

/* Dosyanin boyutunu/ilk kumesini/tarihini klasor girdisine yaz */
static int update_entry(const struct node *n) {
    if (n->is_root) return 0;
    uint64_t lba;
    struct dirent83 *e = entry_ptr(n->ent_clus, n->ent_idx, &lba);
    if (!e) return -E_IO;
    e->size = (n->attr & ATTR_DIR) ? 0 : n->size;
    e->clus_hi = (uint16_t)(n->first >> 16);
    e->clus_lo = (uint16_t)n->first;
    fat_now(&e->mdate, &e->mtime);
    e->adate = e->mdate;
    return cache_flush(lba);
}

/* ================= Acik dosyalar ================= */

#define MAX_OPEN 128
struct ofile {
    bool        used;
    uint64_t    owner;            /* surec numarasi */
    struct node n;
    uint32_t    pos_index, pos_clus;  /* son bilinen konum: (kacinci kume, numarasi) */
};
static struct ofile files[MAX_OPEN];

static int file_alloc(uint64_t owner, const struct node *n) {
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < MAX_OPEN; i++) {
            if (files[i].used) continue;
            files[i] = (struct ofile){ .used = true, .owner = owner, .n = *n };
            return i;
        }
        /* Dolu: biten sureclerin kapatmadan biraktiklarini temizle */
        for (int i = 0; i < MAX_OPEN; i++) if (files[i].used && !proc_alive((long)files[i].owner)) files[i].used = false;
    }
    return -E_MFILE;
}

static struct ofile *file_get(uint64_t owner, int64_t id) {
    if (id < 0 || id >= MAX_OPEN || !files[id].used || files[id].owner != owner) return NULL;
    return &files[id];
}

/* Dosyanin index. kumesini bul (gerekirse zinciri buyut). 0: yok / hata */
static uint32_t cluster_at(struct ofile *f, uint32_t index, bool grow) {
    if (!f->n.first) {
        if (!grow) return 0;
        uint32_t c = alloc_cluster(0, false);
        if (!c) return 0;
        f->n.first = c;
        f->pos_index = 0; f->pos_clus = c;
    }
    uint32_t i = 0, c = f->n.first;
    if (f->pos_clus && f->pos_index <= index) { i = f->pos_index; c = f->pos_clus; }
    while (i < index) {
        uint32_t next = fat_get(c);
        if (!valid_cluster(next)) {
            if (!grow) return 0;
            next = alloc_cluster(c, false);
            if (!next) return 0;
        }
        c = next;
        i++;
    }
    f->pos_index = index; f->pos_clus = c;
    return c;
}

/* Bir kume ve ardindan gelen bitisik kumeler: tek seferde okunabilecek uzunluk */
static uint32_t contiguous_bytes(uint32_t c, uint32_t want) {
    uint32_t bytes = cluster_bytes;
    while (bytes < want && bytes + cluster_bytes <= sizeof iobuf) {
        uint32_t next = fat_get(c);
        if (next != c + 1) break;
        c = next;
        bytes += cluster_bytes;
    }
    return bytes;
}

static long file_read(struct ofile *f, uint64_t off, uint64_t len, uint8_t *dst) {
    if (f->n.attr & ATTR_DIR) return -E_ISDIR;
    if (off >= f->n.size) return 0;
    if (len > f->n.size - off) len = f->n.size - off;
    uint64_t done = 0;
    while (done < len) {
        uint64_t pos = off + done;
        uint32_t c = cluster_at(f, (uint32_t)(pos / cluster_bytes), false);
        if (!c) return done ? (long)done : -E_IO;
        uint32_t within = (uint32_t)(pos % cluster_bytes);
        uint32_t span = contiguous_bytes(c, within + (uint32_t)(len - done));
        uint32_t n = span - within;
        if (n > len - done) n = (uint32_t)(len - done);
        uint32_t first_sec = within / SECTOR;
        uint32_t nsec = (within % SECTOR + n + SECTOR - 1) / SECTOR;
        if (disk_read(cluster_lba(c) + first_sec, nsec, iobuf) < 0) return done ? (long)done : -E_IO;
        memcpy(dst + done, iobuf + within % SECTOR, n);
        done += n;
    }
    return (long)done;
}

static long file_write(struct ofile *f, uint64_t off, uint64_t len, const uint8_t *src) {
    if (f->n.attr & ATTR_DIR) return -E_ISDIR;
    if (off + len > 0xFFFFFFFFull) return -E_NOSPC;          /* FAT32: dosya en fazla 4 GiB */
    /* Dosyanin sonundan ileri yaziliyorsa arayi sifirla */
    while (f->n.size < off) {
        uint64_t gap = off - f->n.size;
        static uint8_t zeros[4096];
        long w = file_write(f, f->n.size, gap < sizeof zeros ? gap : sizeof zeros, zeros);
        if (w <= 0) return w < 0 ? w : -E_NOSPC;
    }
    uint64_t done = 0;
    while (done < len) {
        uint64_t pos = off + done;
        uint32_t c = cluster_at(f, (uint32_t)(pos / cluster_bytes), true);
        if (!c) break;
        uint32_t within = (uint32_t)(pos % cluster_bytes);
        uint32_t n = cluster_bytes - within;
        if (n > len - done) n = (uint32_t)(len - done);
        /* Sonraki kumeler diskte hemen arkadaysa hepsini tek seferde yaz */
        uint32_t index = (uint32_t)(pos / cluster_bytes), last = c;
        while (done + n < len && within + n + cluster_bytes <= sizeof iobuf) {
            uint32_t next = cluster_at(f, ++index, true);
            if (next != last + 1) break;                     /* bitisik degil: sonraki turda */
            last = next;
            uint32_t more = cluster_bytes;
            if (more > len - done - n) more = (uint32_t)(len - done - n);
            n += more;
        }
        uint32_t first_sec = within / SECTOR;
        uint32_t nsec = (within % SECTOR + n + SECTOR - 1) / SECTOR;
        uint64_t lba = cluster_lba(c) + first_sec;
        /* Sektorun bir kismi yaziliyorsa once eskisini oku (oku-degistir-yaz) */
        bool partial_head = within % SECTOR != 0;
        bool partial_tail = (within + n) % SECTOR != 0;
        /* Sektorun basi bile dosyanin sonundan sonraysa eski veri yok: okumaya gerek yok */
        bool beyond = pos - within % SECTOR >= f->n.size;
        if (!beyond && (partial_head || partial_tail)) {
            if (disk_read(lba, nsec, iobuf) < 0) break;
        } else if (partial_head || partial_tail) {
            memset(iobuf, 0, nsec * SECTOR);
        }
        memcpy(iobuf + within % SECTOR, src + done, n);
        if (disk_write(lba, nsec, iobuf) < 0) break;
        cache_forget(lba, nsec);
        done += n;
        if (pos + n > f->n.size) f->n.size = (uint32_t)(pos + n);
    }
    if (done && update_entry(&f->n) < 0) return -E_IO;
    return done ? (long)done : -E_NOSPC;
}

static int file_truncate(struct ofile *f, uint64_t size) {
    if (f->n.attr & ATTR_DIR) return -E_ISDIR;
    if (size > f->n.size) {                                   /* buyutme: sona sifir ekle */
        static uint8_t none[1];
        long w = file_write(f, size, 0, none);
        return f->n.size == size ? 0 : (w < 0 ? (int)w : -E_NOSPC);
    }
    uint32_t keep = (uint32_t)((size + cluster_bytes - 1) / cluster_bytes);
    if (keep == 0) {
        free_chain(f->n.first);
        f->n.first = 0;
    } else {
        uint32_t last = cluster_at(f, keep - 1, false);
        if (last) { uint32_t rest = fat_get(last); fat_set(last, EOC); free_chain(rest); }
    }
    f->pos_index = 0; f->pos_clus = 0;
    f->n.size = (uint32_t)size;
    return update_entry(&f->n);
}

/* ================= Istemciler ================= */

#define MAX_CLIENTS 48              /* ayni anda dosya kullanan surec */
static struct { uint64_t pid; int handle; uint8_t *va; } clients[MAX_CLIENTS];

static uint8_t *client_buf(uint64_t pid) {
    for (int i = 0; i < MAX_CLIENTS; i++) if (clients[i].pid == pid) return clients[i].va;
    return NULL;
}

static long attach(uint64_t pid, int h) {
    if (h < 0) return -E_BADF;
    if (mem_size(h) < FS_BUFFER_SIZE) { handle_close(h); return -E_INVAL; }
    /* Biten sureclerin tamponlarini birak (paylasilan bellek ancak boylece geri doner) */
    for (int i = 0; i < MAX_CLIENTS; i++)
        if (clients[i].pid && clients[i].pid != pid && !proc_alive((long)clients[i].pid)) {
            mem_unmap(clients[i].va);
            handle_close(clients[i].handle);
            clients[i].pid = 0;
        }
    int slot = -1;
    for (int i = 0; i < MAX_CLIENTS && slot < 0; i++) if (clients[i].pid == pid) slot = i;
    for (int i = 0; i < MAX_CLIENTS && slot < 0; i++) if (!clients[i].pid) slot = i;
    if (slot < 0) { handle_close(h); return -E_MFILE; }
    if (clients[slot].pid) { mem_unmap(clients[slot].va); handle_close(clients[slot].handle); }
    clients[slot].pid = 0;
    void *va = mem_map(h);
    if ((long)va < 0) { handle_close(h); return (long)va; }
    clients[slot].pid = pid; clients[slot].handle = h; clients[slot].va = va;
    return 0;
}

/* Tampondaki yolu al (sonu '\0' olmali) */
static const char *get_path(uint8_t *buf, size_t off) {
    for (size_t i = off; i < off + FS_PATH_MAX && i < FS_BUFFER_SIZE; i++) if (!buf[i]) return (const char *)buf + off;
    return NULL;
}

static void fill_dirent(struct fs_dirent *d, const struct node *n) {
    memset(d, 0, sizeof *d);
    d->size = n->size;
    d->attr = ((n->attr & ATTR_DIR) ? FS_ATTR_DIR : 0) | ((n->attr & ATTR_RO) ? FS_ATTR_READONLY : 0);
    d->mtime = n->mtime;
    strncpy_safe(d->name, n->name, sizeof d->name);
}

static bool valid_name(const char *name) {
    if (!*name || strcmp(name, ".") == 0 || strcmp(name, "..") == 0) return false;
    for (const char *s = name; *s; s++) if (strchr("/\\:*?\"<>|", *s) || (unsigned char)*s < 0x20) return false;
    return true;
}

static long do_open(uint64_t pid, const char *path, int flags, struct ipc_msg *m) {
    struct node n, parent;
    const char *last;
    int r = lookup(path, &n, &parent, &last);
    if (r == -E_NOENT && (flags & O_CREAT) && last) {
        if (!valid_name(last)) return -E_INVAL;
        r = create_entry(&parent, last, ATTR_ARCHIVE, 0, 0, &n);
        if (r < 0) return r;
    } else if (r < 0) {
        return r;
    } else if ((flags & O_CREAT) && (flags & O_EXCL)) {
        return -E_EXIST;
    }
    if ((n.attr & ATTR_DIR) && (flags & O_ACCMODE) != O_RDONLY) return -E_ISDIR;
    if (!(n.attr & ATTR_DIR) && (flags & O_DIRECTORY)) return -E_NOTDIR;
    if ((n.attr & ATTR_RO) && (flags & O_ACCMODE) != O_RDONLY) return -E_PERM;
    int id = file_alloc(pid, &n);
    if (id < 0) return id;
    if ((flags & O_TRUNC) && (flags & O_ACCMODE) != O_RDONLY && n.size) {
        r = file_truncate(&files[id], 0);
        if (r < 0) { files[id].used = false; return r; }
    }
    m->arg[1] = files[id].n.size;
    m->arg[2] = (n.attr & ATTR_DIR) ? FS_ATTR_DIR : 0;
    return id;
}

static long do_readdir(struct ofile *f, uint64_t start, uint8_t *buf, struct ipc_msg *m) {
    if (!(f->n.attr & ATTR_DIR)) return -E_NOTDIR;
    struct dir_iter it;
    iter_start(&it, f->n.first ? f->n.first : root_clus);
    struct node n;
    uint64_t index = 0;
    long count = 0, max = FS_BUFFER_SIZE / sizeof(struct fs_dirent);
    int r;
    while (count < max && (r = iter_next(&it, &n)) > 0) {
        if (strcmp(n.name, ".") == 0 || strcmp(n.name, "..") == 0) continue;
        if (index++ < start) continue;
        fill_dirent((struct fs_dirent *)buf + count, &n);
        count++;
    }
    m->arg[1] = (int64_t)(start + count);
    return count;
}

static bool dir_is_empty(uint32_t first) {
    struct dir_iter it;
    iter_start(&it, first);
    struct node n;
    while (iter_next(&it, &n) > 0)
        if (strcmp(n.name, ".") != 0 && strcmp(n.name, "..") != 0) return false;
    return true;
}

static bool path_is_open(const struct node *n) {
    for (int i = 0; i < MAX_OPEN; i++)
        if (files[i].used && files[i].n.ent_clus == n->ent_clus && files[i].n.ent_idx == n->ent_idx) {
            if (proc_alive((long)files[i].owner)) return true;
            files[i].used = false;
        }
    return false;
}

static long do_mkdir(const char *path) {
    struct node n, parent;
    const char *last;
    int r = lookup(path, &n, &parent, &last);
    if (r == 0) return -E_EXIST;
    if (r != -E_NOENT || !last) return r;
    if (!valid_name(last)) return -E_INVAL;
    uint32_t c = alloc_cluster(0, true);
    if (!c) return -E_NOSPC;
    r = create_entry(&parent, last, ATTR_DIR, c, 0, &n);
    if (r < 0) { free_chain(c); return r; }
    /* "." (kendisi) ve ".." (ust klasor; kok ise 0) girdileri */
    uint64_t lba;
    struct dirent83 *e = entry_ptr(c, 0, &lba);
    if (!e) return -E_IO;
    uint32_t up = parent.is_root ? 0 : parent.first;
    for (int k = 0; k < 2; k++) {
        memset(&e[k], 0, sizeof e[k]);
        memset(e[k].name, ' ', 11);
        e[k].name[0] = '.';
        if (k == 1) e[k].name[1] = '.';
        e[k].attr = ATTR_DIR;
        fat_now(&e[k].mdate, &e[k].mtime);
        e[k].cdate = e[k].adate = e[k].mdate; e[k].ctime = e[k].mtime;
        uint32_t cl = k == 0 ? c : up;
        e[k].clus_hi = (uint16_t)(cl >> 16); e[k].clus_lo = (uint16_t)cl;
    }
    return cache_flush(lba);
}

static long do_unlink(const char *path) {
    struct node n;
    int r = lookup(path, &n, NULL, NULL);
    if (r < 0) return r;
    if (n.is_root) return -E_PERM;
    if (n.attr & ATTR_RO) return -E_PERM;
    if ((n.attr & ATTR_DIR) && !dir_is_empty(n.first)) return -E_NOTEMPTY;
    if (path_is_open(&n)) return -E_AGAIN;
    r = delete_entries(&n);
    if (r < 0) return r;
    free_chain(n.first);
    return 0;
}

static long do_rename(const char *from, const char *to) {
    struct node src, dst, parent;
    const char *last;
    int r = lookup(from, &src, NULL, NULL);
    if (r < 0) return r;
    if (src.is_root) return -E_PERM;
    r = lookup(to, &dst, &parent, &last);
    bool same_entry = r == 0 && dst.ent_clus == src.ent_clus && dst.ent_idx == src.ent_idx;
    if (r == 0 && !same_entry) {
        /* Hedef baska bir dosya: POSIX'teki gibi onun yerine gec (klasor ise hayir) */
        if (dst.attr & ATTR_DIR) return -E_EXIST;
        if (src.attr & ATTR_DIR) return -E_NOTDIR;
        if (path_is_open(&dst)) return -E_AGAIN;
    } else if (r < 0 && (r != -E_NOENT || !last)) {
        return r;
    }
    if (same_entry && strcmp(dst.name, last) == 0) return 0;     /* hicbir sey degismiyor */
    if (!valid_name(last)) return -E_INVAL;
    /* Klasoru kendi icine tasimak yasak */
    if (src.attr & ATTR_DIR) {
        size_t fl = strlen(from);
        if (strncmp(to, from, fl) == 0 && to[fl] == '/') return -E_INVAL;
    }
    if (path_is_open(&src)) return -E_AGAIN;

    if (r == 0 && !same_entry) {
        if ((r = delete_entries(&dst)) < 0) return r;
        free_chain(dst.first);
        if ((r = lookup(from, &src, NULL, NULL)) < 0) return r;
    }
    /* Once eski girdiyi sil, sonra yenisini yaz (ayni klasorde yer de acilmis olur) */
    if ((r = delete_entries(&src)) < 0) return r;
    struct node created;
    r = create_entry(&parent, last, src.attr, src.first, src.size, &created);
    if (r < 0) {
        /* Yeni ad yazilamadi (ornegin yer yok): eski adla geri koymayi dene */
        struct node back, orig_parent;
        const char *orig_last;
        if (lookup(from, &back, &orig_parent, &orig_last) == -E_NOENT && orig_last)
            create_entry(&orig_parent, orig_last, src.attr, src.first, src.size, &created);
        return r;
    }
    /* Tasinan klasorun ".." girdisi yeni ust klasoru gostersin */
    if ((src.attr & ATTR_DIR) && src.first) {
        uint64_t lba;
        struct dirent83 *e = entry_ptr(src.first, 1, &lba);
        if (e && e->name[0] == '.' && e->name[1] == '.') {
            uint32_t up = parent.is_root ? 0 : parent.first;
            e->clus_hi = (uint16_t)(up >> 16); e->clus_lo = (uint16_t)up;
            cache_flush(lba);
        }
    }
    return 0;
}

/* ================= Baslatma ================= */

/* Aygitin gercek blok boyutu (512'nin kati): bolum tablosundaki adresler bu birimdedir */
static uint32_t native_block(void) {
    struct ipc_msg m, r;
    msg_init(&m, BLK_INFO);
    m.arg[BLK_ARG_DISK] = disk_no;
    if (ipc_call(disk, &m, &r) || r.arg[0] < 0) return SECTOR;
    uint32_t b = (uint32_t)r.arg[3];
    return b >= SECTOR && b <= 4096 && !(b & (b - 1)) ? b : SECTOR;
}

static int mount(void) {
    uint8_t sec[SECTOR];
    if (disk_read(0, 1, sec) < 0) return -E_IO;
    part_lba = 0;
    if (sec[510] == 0x55 && sec[511] == 0xAA && !(sec[0] == 0xEB || sec[0] == 0xE9)) {
        for (int i = 0; i < 4; i++) {                          /* MBR: FAT32 bolumunu bul */
            uint8_t *p = sec + 446 + i * 16;
            if (p[4] == 0x0B || p[4] == 0x0C) {
                part_lba = p[8] | p[9] << 8 | p[10] << 16 | (uint32_t)p[11] << 24;
                part_lba *= native_block() / SECTOR;           /* 4 KiB bloklu diskte adres 4 KiB birimindedir */
                break;
            }
        }
        if (!part_lba) return -E_NOENT;
        if (disk_read(part_lba, 1, sec) < 0) return -E_IO;
    }
    uint16_t bps = sec[11] | sec[12] << 8;
    sec_per_clus = sec[13];
    reserved = sec[14] | sec[15] << 8;
    nfats = sec[16];
    uint16_t root_entries = sec[17] | sec[18] << 8;
    uint32_t total16 = sec[19] | sec[20] << 8, total32;
    memcpy(&total32, sec + 32, 4);
    memcpy(&fat_size, sec + 36, 4);
    memcpy(&root_clus, sec + 44, 4);
    fsinfo_sec = sec[48] | sec[49] << 8;
    if (bps < SECTOR || bps > 4096 || (bps & (bps - 1)) || !sec_per_clus || !nfats || root_entries != 0 || !fat_size)
        return -E_INVAL;                                       /* FAT32 degil */
    uint32_t total = total16 ? total16 : total32;
    /* 4 KiB sektorlu FAT (4 KiB bloklu disklerde boyle bicimlenir): butun sayilari 512'lik
     * sektore cevir; dosya sunucusunun geri kalani hep 512'lik sektorle calisir. */
    uint32_t f = bps / SECTOR;
    sec_per_clus *= f; reserved *= f; fat_size *= f; total *= f;
    if (fsinfo_sec && fsinfo_sec != 0xFFFF) fsinfo_sec *= f;
    if (sec_per_clus > 128) return -E_INVAL;                  /* 64 KiB'tan buyuk kume desteklenmiyor */
    data_lba = part_lba + reserved + (uint64_t)nfats * fat_size;
    total_clusters = (uint32_t)((total - (data_lba - part_lba)) / sec_per_clus);
    cluster_bytes = sec_per_clus * SECTOR;
    memcpy(volume_label, sec + 71, 11);
    volume_label[11] = '\0';
    for (int i = 10; i >= 0 && volume_label[i] == ' '; i--) volume_label[i] = '\0';

    /* Bos kume sayisi: FSInfo'da yaziyorsa ona guven, yoksa say */
    free_count = 0xFFFFFFFF; next_free = 2;
    if (fsinfo_sec && fsinfo_sec != 0xFFFF) {
        uint8_t *s = cache_get(part_lba + fsinfo_sec);
        uint32_t sig1, sig2;
        if (s) {
            memcpy(&sig1, s, 4); memcpy(&sig2, s + 484, 4);
            if (sig1 == 0x41615252 && sig2 == 0x61417272) { memcpy(&free_count, s + 488, 4); memcpy(&next_free, s + 492, 4); }
        }
    }
    if (free_count > total_clusters) {
        free_count = 0;
        for (uint32_t c = 2; c < total_clusters + 2; c++) if (fat_get(c) == 0) free_count++;
    }
    return 0;
}

/* Bagli disk degistiyse (cikarildi, yenisi takildi) ya da guvenle cikarildiysa doner */
#define SERVE_GONE    1
#define SERVE_EJECTED 2

/* Disk takili mi? Ek diskler icin: surucunun verdigi "ortam numarasi" (USB bellek her
 * takilista artar; sabit diskler 0 doner) ya da -hata (cikarilmis). */
static long media_check(void) {
    struct ipc_msg m, r;
    msg_init(&m, BLK_INFO);
    m.arg[2] = 0;
    m.arg[BLK_ARG_DISK] = disk_no;
    int err = ipc_call(disk, &m, &r);
    if (err) return err;
    if (r.arg[0] < 0) return r.arg[0];
    return r.arg[2];
}

static void print_mounted(void) {
    unsigned long total = (unsigned long)((uint64_t)total_clusters * cluster_bytes >> 20);
    unsigned long freem = (unsigned long)((uint64_t)free_count * cluster_bytes >> 20);
    if (disk_no) printf("%s: %s \"%s\" /%s klasörüne bağlandı: %lu MiB, %lu MiB boş\n", my_name, disk_name,
                        volume_label, disk_name, total, freem);
    else printf("dosya: FAT32 \"%s\" bağlandı: %lu MiB, %lu MiB boş\n", volume_label, total, freem);
}

/* Disk birakilinca her seyi unut: acik dosyalar, onbellek, istemci tamponlari */
static void forget_all(void) {
    for (int i = 0; i < MAX_OPEN; i++) files[i].used = false;
    for (int i = 0; i < CACHE_N; i++) { cache[i].valid = false; cache[i].dirty = false; }
    dirty_count = 0;
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (!clients[i].pid) continue;
        mem_unmap(clients[i].va);
        handle_close(clients[i].handle);
        clients[i].pid = 0;
    }
}

static int serve(int port, long gen);

int main(int argc, char **argv) {
    /* "dosya disk2": ek disk. Disk ne zaman gelirse (acilista ya da sonradan takilan USB
     * bellek) baglanir; cikarilinca birakilir ve yenisi beklenir. */
    if (argc > 1 && strncmp(argv[1], "disk", 4) == 0 && argv[1][4] >= '1' && argv[1][4] <= '9' && !argv[1][5]) {
        disk_no = argv[1][4] - '0';
        snprintf(disk_name, sizeof disk_name, "disk%d", disk_no);
        snprintf(my_name, sizeof my_name, "dosya%d", disk_no);
        long skip_gen = -1;                  /* bu ortami baglama (guvenle cikarildi ya da FAT32 degil) */
        for (int round = 0; ; round++) {
            int dn = name_lookup(disk_name);
            if (dn < 0) { sleep_ms(round < 150 ? 200 : 1000); continue; }
            handle_close(dn);
            long gen = disk_connect() < 0 ? -E_IO : media_check();
            if (gen < 0 || gen == skip_gen) { sleep_ms(1000); continue; }
            int err = mount();
            if (err < 0) {
                if (err == -E_IO) { sleep_ms(1000); continue; }
                printf("%s: %s üzerinde FAT32 dosya sistemi bulunamadı\n", my_name, disk_name);
                skip_gen = gen;
                continue;
            }
            int port = port_create();
            if (port < 0 || name_register(my_name, port) < 0) {
                printf("%s: kayıt başarısız\n", my_name);
                if (port >= 0) handle_close(port);
                forget_all();
                sleep_ms(1000);
                continue;
            }
            print_mounted();
            if (gen > 0) timer_set(port, 1000, 1000);     /* cikarilabilir: saniyede bir bak */
            int why = serve(port, gen);
            handle_close(port);                           /* ad isim sunucusundan duser */
            forget_all();
            if (why == SERVE_EJECTED) {
                printf("%s: /%s güvenle çıkarılabilir\n", my_name, disk_name);
                skip_gen = gen;
            } else {
                printf("%s: /%s çıkarıldı\n", my_name, disk_name);
                skip_gen = -1;
            }
        }
    }
    int err = disk_connect();
    if (err < 0) { printf("%s: disk bulunamadı (%d)\n", my_name, err); return 0; }
    if ((err = mount()) < 0) { printf("%s: %s üzerinde FAT32 dosya sistemi bulunamadı (%d)\n", my_name, disk_name, err); return 0; }

    int port = port_create();
    if (port < 0 || name_register(my_name, port) < 0) { printf("%s: kayıt başarısız\n", my_name); return 1; }
    print_mounted();
    serve(port, 0);
    return 0;
}

static int serve(int port, long gen) {
    struct ipc_msg m;
    int reply = IPC_NO_HANDLE;
    for (;;) {
        if (port_reply_wait(reply, &m, port) < 0) { reply = IPC_NO_HANDLE; continue; }
        reply = m.reply;
        if (m.type == IPC_TYPE_TIMER) {                       /* cikarilabilir disk: hala takili mi */
            reply = IPC_NO_HANDLE;
            if (media_check() != gen) return SERVE_GONE;
            continue;
        }
        uint64_t pid = m.sender;
        uint8_t *buf = client_buf(pid);
        uint32_t free_before = free_count;
        long r;

        if (m.type == FS_UNMOUNT) {                           /* guvenle cikarma */
            if (!disk_no) r = -E_BUSY;
            else {
                r = write_fsinfo();
                if (cache_sync() < 0 || r < 0) r = -E_IO;
                else {
                    struct ipc_msg fl; msg_init(&fl, BLK_FLUSH); fl.arg[BLK_ARG_DISK] = disk_no;
                    struct ipc_msg fr;
                    ipc_call(disk, &fl, &fr);
                    r = 0;
                }
            }
            if (r == 0) {                                     /* cevabi simdi ver, sonra birak */
                m.cap = IPC_NO_HANDLE; m.reply = IPC_NO_HANDLE; m.arg[0] = 0; m.length = 0;
                if (reply >= 0) { port_send(reply, &m); handle_close(reply); }
                return SERVE_EJECTED;
            }
        } else if (m.type == FS_ATTACH) {
            r = attach(pid, m.cap);
            m.cap = IPC_NO_HANDLE;
        } else if (m.type == FS_SYNC) {
            r = write_fsinfo();
        } else if (m.type == FS_STATFS) {
            r = cluster_bytes;                                /* arg0 = kume boyutu */
            m.arg[1] = total_clusters; m.arg[2] = free_count;
            msg_set_text(&m, volume_label);
        } else if (!buf) {
            r = -E_BADF;                                     /* once FS_ATTACH gerekli */
        } else {
            struct ofile *f;
            const char *path, *path2;
            switch (m.type) {
            case FS_OPEN:
                r = (path = get_path(buf, 0)) ? do_open(pid, path, (int)m.arg[0], &m) : -E_NAMETOOLONG;
                break;
            case FS_CLOSE:
                if ((f = file_get(pid, m.arg[0]))) { f->used = false; r = 0; } else r = -E_BADF;
                break;
            case FS_READ:
                if (!(f = file_get(pid, m.arg[0]))) { r = -E_BADF; break; }
                if (m.arg[1] < 0 || m.arg[2] < 0) { r = -E_INVAL; break; }
                r = file_read(f, (uint64_t)m.arg[1], (uint64_t)m.arg[2] < FS_BUFFER_SIZE ? (uint64_t)m.arg[2] : FS_BUFFER_SIZE, buf);
                break;
            case FS_WRITE:
                if (!(f = file_get(pid, m.arg[0]))) { r = -E_BADF; break; }
                if (m.arg[1] < 0 || m.arg[2] < 0 || m.arg[2] > FS_BUFFER_SIZE) { r = -E_INVAL; break; }
                r = m.arg[2] ? file_write(f, (uint64_t)m.arg[1], (uint64_t)m.arg[2], buf) : 0;
                break;
            case FS_TRUNCATE:
                if (!(f = file_get(pid, m.arg[0]))) { r = -E_BADF; break; }
                r = m.arg[1] < 0 ? -E_INVAL : file_truncate(f, (uint64_t)m.arg[1]);
                break;
            case FS_STAT: {
                struct node n;
                if (!(path = get_path(buf, 0))) { r = -E_NAMETOOLONG; break; }
                r = lookup(path, &n, NULL, NULL);
                if (r == 0) {
                    m.arg[1] = n.size;
                    m.arg[2] = ((n.attr & ATTR_DIR) ? FS_ATTR_DIR : 0) | ((n.attr & ATTR_RO) ? FS_ATTR_READONLY : 0);
                    m.arg[3] = n.mtime;
                }
                break;
            }
            case FS_FSTAT:
                if (!(f = file_get(pid, m.arg[0]))) { r = -E_BADF; break; }
                r = 0;
                m.arg[1] = f->n.size;
                m.arg[2] = (f->n.attr & ATTR_DIR) ? FS_ATTR_DIR : 0;
                m.arg[3] = f->n.mtime;
                break;
            case FS_READDIR:
                r = (f = file_get(pid, m.arg[0])) ? do_readdir(f, (uint64_t)m.arg[1], buf, &m) : -E_BADF;
                break;
            case FS_MKDIR:
                r = (path = get_path(buf, 0)) ? do_mkdir(path) : -E_NAMETOOLONG;
                break;
            case FS_UNLINK:
                r = (path = get_path(buf, 0)) ? do_unlink(path) : -E_NAMETOOLONG;
                break;
            case FS_RENAME:
                path = get_path(buf, 0);
                path2 = path ? get_path(buf, strlen(path) + 1) : NULL;
                r = path2 ? do_rename(path, path2) : -E_NAMETOOLONG;
                break;
            default:
                r = -E_NOSYS;
            }
        }
        if (free_count != free_before) write_fsinfo();       /* bos alan bilgisini guncel tut */
        if (cache_sync() < 0 && r >= 0) r = -E_IO;          /* cevaptan once her sey diskte */
        if (m.cap >= 0) handle_close(m.cap);
        m.cap = IPC_NO_HANDLE;
        m.reply = IPC_NO_HANDLE;
        m.arg[0] = r;
        if (m.type != FS_STATFS) m.length = 0;
    }
}

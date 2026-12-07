/* disk-bilgi - Disk surucusuyle konusur: disk bilgisi, bolum tablosu ve okuma hizi.
 * Kullanim: disk-bilgi [disk numarasi]   (varsayilan 0: disk0) */
#include <pyos.h>
#include <pyos/block.h>

static int disk, disk_no;
static uint8_t *buf;

static long blk(uint32_t type, uint64_t lba, uint64_t count, uint64_t off) {
    struct ipc_msg m, r;
    msg_init(&m, type);
    m.arg[0] = (int64_t)lba; m.arg[1] = (int64_t)count; m.arg[2] = (int64_t)off;
    m.arg[BLK_ARG_DISK] = disk_no;
    int err = ipc_call(disk, &m, &r);
    return err ? err : r.arg[0];
}

int main(int argc, char **argv) {
    if (argc > 1 && argv[1][0] >= '0' && argv[1][0] <= '9') disk_no = argv[1][0] - '0';
    char name[8];
    snprintf(name, sizeof name, "disk%d", disk_no);
    disk = name_wait(name, 2000);
    if (disk < 0) { printf("disk-bilgi: %s bulunamadı (%d)\n", name, disk); return 1; }

    struct ipc_msg m, r;
    msg_init(&m, BLK_INFO);
    m.arg[BLK_ARG_DISK] = disk_no;
    if (ipc_call(disk, &m, &r) < 0 || r.arg[0] < 0) { printf("disk-bilgi: bilgi alınamadı\n"); return 1; }
    char model[48];
    memcpy(model, r.data, r.length < 47 ? r.length : 47);
    model[r.length < 47 ? r.length : 47] = '\0';
    printf("%s: %s, %ld sektör x %ld bayt = %ld MiB\n", name, model, (long)r.arg[0], (long)r.arg[1],
           (long)(r.arg[0] * r.arg[1] / (1024 * 1024)));

    /* Paylasilan tampon: surucu okudugunu buraya yazacak */
    int h = mem_create(65536, 0);
    buf = mem_map(h);
    if (h < 0 || (long)buf < 0) { printf("disk-bilgi: tampon oluşturulamadı\n"); return 1; }
    msg_init(&m, BLK_ATTACH);
    m.cap = h;
    m.arg[BLK_ARG_DISK] = disk_no;
    if (ipc_call(disk, &m, &r) < 0 || r.arg[0] < 0) { printf("disk-bilgi: tampon verilemedi\n"); return 1; }

    long e = blk(BLK_READ, 0, 1, 0);
    if (e < 0) { printf("disk-bilgi: okuma hatası %ld\n", e); return 1; }
    if (buf[510] != 0x55 || buf[511] != 0xAA) printf("Bölüm tablosu (MBR) yok\n");
    else {
        printf("Bölümler:\n");
        for (int i = 0; i < 4; i++) {
            uint8_t *p = buf + 446 + i * 16;
            uint32_t start = p[8] | p[9] << 8 | p[10] << 16 | (uint32_t)p[11] << 24;
            uint32_t count = p[12] | p[13] << 8 | p[14] << 16 | (uint32_t)p[15] << 24;
            if (!p[4]) continue;
            printf("  %d: tür 0x%02x%s, başlangıç %u, %u MiB\n", i + 1, p[4],
                   p[4] == 0x0B || p[4] == 0x0C ? " (FAT32)" : "", start, count / 2048);
        }
    }

    /* Hiz olcumu: 8 MiB oku (64 KiB'lik parcalarla) */
    long t0 = uptime_ms();
    for (uint64_t lba = 0; lba < 16384; lba += 128) {
        if ((e = blk(BLK_READ, lba, 128, 0)) < 0) { printf("disk-bilgi: okuma hatası %ld\n", e); return 1; }
    }
    long ms = uptime_ms() - t0;
    printf("8 MiB okuma: %ld ms (~%ld MiB/sn)\n", ms, ms ? 8000 / ms : 0);
    return 0;
}

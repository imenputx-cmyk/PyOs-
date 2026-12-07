#include <services.h>
#include <process.h>
#include <modules.h>
#include <sched.h>
#include <kprintf.h>
#include <console.h>
#include <ipc.h>
#include <pci.h>
#include <timer.h>
#include <string.h>

struct service {
    const char        *program;
    const char        *name;           /* surec adi (bos: program adi) */
    const char        *args;           /* "ad\0arg1\0..." (NULL: arguman yok) */
    size_t             args_len;
    bool               optional;       /* gerekmiyorsa (orn. ikinci disk yok) sessizce biter */
    bool               silent;         /* baslarken mesaj yazma (ek diskler kendi mesajini yazar) */
    bool               storage;        /* disk surucusu: oncekiler "hazir" deyince disk numarasi alir */
    const char        *description;
    struct spawn_opts  opts;
    bool               restart;        /* cokerse yeniden baslat */
    bool               needs_pci;      /* bir PCI aygitinin surucusu: once aygiti bul */
    uint8_t            pci_class, pci_sub, pci_progif;
    uint16_t           pci_vendor;     /* 0: her uretici (ayni sinifta farkli kartlar icin) */
    uint64_t           pid;
    uint32_t           restarts;
    uint64_t           started_at;     /* ms */
    uint32_t           quick_fails;    /* baslar baslamaz arka arkaya cokme sayisi */
    char               argbuf[96];
};

static struct service services[] = {
    { .program = "isimler", .description = "isim sunucusu",   .opts = { .name_server = true } },
    { .program = "klavye",  .description = "klavye ve fare sürücüsü",
      .opts = { .io_base = 0x60, .io_count = 5, .irq_mask = (1u << 1) | (1u << 12) }, .restart = true },
    /* Disk suruculeri sirayla numara alir (disk0 = kok): her biri kendinden oncekilerin
     * "<ad>-hazir" kaydini bekler, sonra ilk bos diskN adini alir. */
    { .program = "ahci",    .description = "SATA disk sürücüsü", .opts = { .dma = true }, .restart = true,
      .needs_pci = true, .pci_class = PCI_CLASS_STORAGE, .pci_sub = PCI_SUB_SATA, .pci_progif = PCI_PROGIF_AHCI,
      .storage = true },
    { .program = "nvme",    .description = "NVMe disk sürücüsü", .opts = { .dma = true }, .restart = true,
      .needs_pci = true, .pci_class = PCI_CLASS_STORAGE, .pci_sub = PCI_SUB_NVM, .pci_progif = PCI_PROGIF_NVME,
      .storage = true, .optional = true },
    { .program = "usb",     .description = "USB sürücüsü (xHCI)", .opts = { .dma = true }, .restart = true,
      .needs_pci = true, .pci_class = PCI_CLASS_SERIAL, .pci_sub = PCI_SUB_USB, .pci_progif = PCI_PROGIF_XHCI,
      .storage = true, .optional = true },
    { .program = "dosya",   .description = "dosya sistemi (FAT32)", .restart = true },
    /* Ag kartlari ayni PCI sinifindadir: ureticiye gore ayrilir. Ilk bulunan "ag-karti" olur. */
    { .program = "e1000",   .description = "ağ kartı sürücüsü (Intel)", .opts = { .dma = true }, .restart = true,
      .needs_pci = true, .pci_class = PCI_CLASS_NETWORK, .pci_sub = PCI_SUB_ETHERNET, .pci_progif = 0,
      .pci_vendor = 0x8086, .optional = true },
    { .program = "rtl8139", .description = "ağ kartı sürücüsü (Realtek)", .opts = { .dma = true }, .restart = true,
      .needs_pci = true, .pci_class = PCI_CLASS_NETWORK, .pci_sub = PCI_SUB_ETHERNET, .pci_progif = 0,
      .pci_vendor = 0x10EC, .optional = true },
    { .program = "ag",      .description = "ağ sunucusu (TCP/IP)", .restart = true, .optional = true },
    { .program = "ses",     .description = "ses sürücüsü (Intel HDA)", .opts = { .dma = true }, .restart = true,
      .needs_pci = true, .pci_class = PCI_CLASS_MULTIMEDIA, .pci_sub = PCI_SUB_HDA, .pci_progif = 0,
      .optional = true },
    /* Ek diskler: her biri icin ayri dosya sunucusu (/disk1, /disk2, /disk3). Disk yoksa biter. */
#define EXTRA_DISK(n) { .program = "dosya", .name = "dosya" #n, .description = "disk" #n " dosya sistemi", \
      .args = "dosya" #n "\0disk" #n, .args_len = sizeof("dosya" #n "\0disk" #n), .restart = true, .optional = true, .silent = true }
    EXTRA_DISK(1), EXTRA_DISK(2), EXTRA_DISK(3),
};
#define SERVICE_COUNT (sizeof services / sizeof services[0])

static bool start(struct service *s) {
    if (s->needs_pci && !s->opts.pci) {
        size_t idx = 0;
        do s->opts.pci = pci_find_class(s->pci_class, s->pci_sub, s->pci_progif, &idx);
        while (s->opts.pci && s->pci_vendor && s->opts.pci->info.vendor != s->pci_vendor);
        if (!s->opts.pci) {
            if (!s->optional) klog(LOG_WARN, "%s için aygıt bulunamadı", s->description);
            return false;
        }
    }
    if (s->storage) {                      /* arguman: once beklenecek suruculer */
        size_t n = 0;
        const char *self = s->name ? s->name : s->program;
        size_t l = strlen(self) + 1;
        memcpy(s->argbuf, self, l); n += l;
        for (struct service *o = services; o < s; o++) {
            if (!o->storage || !o->pid) continue;
            const char *on = o->name ? o->name : o->program;
            if (n + strlen(on) + 7 > sizeof s->argbuf) break;
            l = strlen(on);
            memcpy(s->argbuf + n, on, l); n += l;
            memcpy(s->argbuf + n, "-hazir", 7); n += 7;
        }
        s->args = s->argbuf; s->args_len = n;
    }
    const struct module *m = module_find(s->program);
    if (!m) { klog(LOG_ERROR, "Servis programı bulunamadı: %s", s->program); return false; }
    const char *err;
    struct process *p = process_spawn(s->name ? s->name : m->name, m->data, m->size, &s->opts, s->args, s->args_len, &err);
    if (!p) { klog(LOG_ERROR, "%s başlatılamadı: %s", s->program, err); return false; }
    s->pid = p->pid;
    s->started_at = timer_ticks();
    return true;
}

static void supervisor(void *arg) {
    (void)arg;
    uint64_t seen = 0;
    for (;;) {
        process_wait_any_exit(&seen);  /* bir surec bitene kadar uyu, sonra servisleri kontrol et */
        for (size_t i = 0; i < SERVICE_COUNT; i++) {
            struct service *s = &services[i];
            if (!s->pid || process_alive(s->pid)) continue;
            int code = -1;
            process_exit_status(s->pid, &code);
            if (code == 0) {                       /* kendi istegiyle, hatasiz bitti */
                if (!s->optional) klog(LOG_INFO, "%s (%s) görevini bitirdi", s->program, s->description);
                s->pid = 0;
                continue;
            }
            /* Hemen cokmeye devam ediyorsa (ornegin aygit bozuk) sonsuza kadar deneme */
            s->quick_fails = timer_ticks() - s->started_at < 2000 ? s->quick_fails + 1 : 0;
            if (s->quick_fails >= 3) {
                klog(LOG_ERROR, "%s (%s) art arda çöktü; vazgeçildi", s->program, s->description);
                s->pid = 0;
                continue;
            }
            if (!s->restart) {
                klog(LOG_ERROR, "%s (%s) durdu; yeniden başlatılamaz", s->program, s->description);
                s->pid = 0;
                continue;
            }
            klog(LOG_WARN, "%s (%s) çöktü, yeniden başlatılıyor...", s->program, s->description);
            s->restarts++;
            if (start(s)) klog(LOG_OK, "%s yeniden çalışıyor (süreç %lu)", s->program, s->pid);
            else s->pid = 0;
        }
    }
}

void services_start(void) {
    for (size_t i = 0; i < SERVICE_COUNT; i++) {
        if (start(&services[i]) && !services[i].silent)
            klog(LOG_OK, "%s başladı: %s (süreç %lu)", services[i].description, services[i].program, services[i].pid);
    }
    thread_create_kernel("gözetmen", supervisor, NULL);
}

size_t services_snapshot(struct service_info *out, size_t max) {
    size_t n = 0;
    for (size_t i = 0; i < SERVICE_COUNT && n < max; i++, n++)
        out[n] = (struct service_info){ services[i].name ? services[i].name : services[i].program, services[i].pid, services[i].restarts };
    return n;
}

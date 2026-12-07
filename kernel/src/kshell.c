#include <kshell.h>
#include <pyos/keyboard.h>
#include <pyos/syscalls.h>
#include <ipc.h>
#include <services.h>
#include <pci.h>
#include <console.h>
#include <kprintf.h>
#include <timer.h>
#include <pmm.h>
#include <vmm.h>
#include <heap.h>
#include <mm.h>
#include <fb.h>
#include <cpu.h>
#include <io.h>
#include <utf8.h>
#include <string.h>
#include <smp.h>
#include <sched.h>
#include <process.h>
#include <modules.h>

#define LINE_MAX 256
#define MAX_ARGS 16

struct key_event { uint32_t key; uint8_t mods; bool pressed; };

static char   line[LINE_MAX];
static char   history[LINE_MAX];
static size_t line_len;

/* ---- Komutlar ---- */

static void cmd_help(int argc, char **argv);

static void cmd_info(int argc, char **argv) {
    (void)argc; (void)argv;
    uint32_t r[12];
    char brand[49] = {0};
    cpuid(0x80000002, 0, &r[0], &r[1], &r[2],  &r[3]);
    cpuid(0x80000003, 0, &r[4], &r[5], &r[6],  &r[7]);
    cpuid(0x80000004, 0, &r[8], &r[9], &r[10], &r[11]);
    memcpy(brand, r, 48);
    const char *b = brand; while (*b == ' ') b++;

    kprintf("İşletim sistemi : PyOs ++ 0.4 (aşama 4)\n");
    kprintf("İşlemci         : %s\n", b);
    kprintf("Çekirdek sayısı : %u\n", cpu_count());
    kprintf("Ekran           : %ux%u piksel\n", fb_width(), fb_height());
    kprintf("Bellek          : %lu MiB\n", pmm_total_pages() * PAGE_SIZE / (1024 * 1024));
    kprintf("Klavye düzeni   : Türkçe Q\n");
}

static void cmd_memory(int argc, char **argv) {
    (void)argc; (void)argv;
    uint64_t total = pmm_total_pages(), used = pmm_used_pages();
    kprintf("Fiziksel bellek : %lu / %lu KiB kullanımda (%lu sayfa boş)\n",
            used * 4, total * 4, total - used);
    kprintf("Sayfa tabloları : %lu tablo (%lu KiB)\n", vmm_page_table_count(), vmm_page_table_count() * 4);
    kprintf("Çekirdek yığını : %lu / %lu bayt kullanımda\n", heap_used_bytes(), heap_total_bytes());
}

static void cmd_uptime(int argc, char **argv) {
    (void)argc; (void)argv;
    uint64_t ms = timer_ticks();
    kprintf("Açılıştan beri %lu dk %lu sn %lu ms geçti.\n", ms / 60000, (ms / 1000) % 60, ms % 1000);
}

static void cmd_cpus(int argc, char **argv) {
    (void)argc; (void)argv;
    kprintf("Çekirdek  APIC  Doluluk  Uyandırma   Şu anki görev\n");
    for (uint32_t i = 0; i < cpu_count(); i++) {
        struct cpu *c = cpu_get(i);
        uint64_t busy = c->ticks ? 100 - c->idle_ticks * 100 / c->ticks : 0;
        struct thread *t = c->current;
        kprintf("   %-6u %-5u  %%%-6lu %5lu/%-5lu %s%s\n", c->id, c->lapic_id, busy, c->kicks_got, c->kicks_sent,
                t ? t->name : "-", i == 0 ? "  (açılış çekirdeği)" : "");
    }
}

static const char *pci_class_name(const struct pci_info *in) {
    switch (in->class_code) {
    case 0x01: return in->subclass == 0x06 ? "SATA (AHCI) disk denetleyicisi" :
                      in->subclass == 0x08 ? "NVMe disk denetleyicisi" :
                      in->subclass == 0x01 ? "IDE disk denetleyicisi" : "depolama denetleyicisi";
    case 0x02: return "ağ kartı";
    case 0x03: return "ekran kartı";
    case 0x04: return "ses / çoklu ortam";
    case 0x06: return in->subclass == 0x00 ? "ana köprü" : in->subclass == 0x01 ? "ISA köprüsü" : "köprü";
    case 0x0C: return in->subclass == 0x03 ? "USB denetleyicisi" : in->subclass == 0x05 ? "SMBus" : "seri veri yolu";
    default:   return "diğer";
    }
}

static void cmd_pci(int argc, char **argv) {
    (void)argc; (void)argv;
    kprintf("  Konum     Üretici:Aygıt  Sınıf     Açıklama\n");
    for (size_t i = 0; i < pci_count(); i++) {
        struct pci_info *in = &pci_get(i)->info;
        kprintf("  %02x:%02x.%x   %04x:%04x      %02x.%02x.%02x  %s%s\n", in->bus, in->dev, in->fn,
                in->vendor, in->device, in->class_code, in->subclass, in->prog_if,
                pci_class_name(in), in->has_msi ? " (MSI)" : "");
    }
}

static void cmd_threads(int argc, char **argv) {
    (void)argc; (void)argv;
    static struct thread_info info[128];
    size_t n = sched_snapshot(info, 128);
    kprintf("  TID  Süreç  Çekirdek  Durum       Süre(ms)  Ad\n");
    size_t idle = 0;
    for (size_t i = n; i-- > 0; ) {       /* en eskiden en yeniye */
        struct thread_info *t = &info[i];
        if (t->idle) { idle++; continue; }
        char pid[8] = "-", cpu[8] = "-";
        if (t->pid) snprintf(pid, sizeof pid, "%lu", t->pid);
        if (t->cpu >= 0) snprintf(cpu, sizeof cpu, "%d", t->cpu);
        const char *state = thread_state_name(t->state);
        kprintf("  %-4lu %-6s %-9s %s", t->tid, pid, cpu, state);
        for (size_t k = utf8_length(state); k < 12; k++) kprintf(" ");
        kprintf("%-9lu %s\n", t->cpu_ticks, t->name);
    }
    console_set_color(CONSOLE_MUTED);
    kprintf("  (+ her çekirdekte bir 'boşta' görevi: %lu adet)\n", idle);
    console_set_color(CONSOLE_TEXT);
}

static void cmd_programs(int argc, char **argv) {
    (void)argc; (void)argv;
    if (!module_count()) { kprintf("Yüklü program yok.\n"); return; }
    kprintf("Çalıştırılabilir programlar:\n");
    for (size_t i = 0; i < module_count(); i++) {
        const struct module *m = module_get(i);
        console_set_color(CONSOLE_ACCENT);
        kprintf("  %-12s", m->name);
        console_set_color(CONSOLE_MUTED);
        kprintf(" %lu bayt\n", m->size);
        console_set_color(CONSOLE_TEXT);
    }
    kprintf("Örnek: çalıştır merhaba   (aynı anda birkaç tane: çalıştır hesap hesap merhaba)\n");
}

static void cmd_run(int argc, char **argv) {
    if (argc < 2) { kprintf("Kullanım: çalıştır <program> [program...]\n"); return; }
    uint64_t pids[MAX_ARGS];
    int started = 0;
    for (int i = 1; i < argc; i++) {
        const struct module *m = module_find(argv[i]);
        if (!m) { klog(LOG_ERROR, "'%s' adında program yok ('programlar' yazın)", argv[i]); continue; }
        const char *err = NULL;
        struct process *p = process_spawn(m->name, m->data, m->size, NULL, NULL, 0, &err);
        if (!p) { klog(LOG_ERROR, "%s başlatılamadı: %s", m->name, err); continue; }
        pids[started++] = p->pid;
    }
    /* Kabuk gibi: hepsi bitene kadar bekle */
    for (int i = 0; i < started; i++)
        while (process_alive(pids[i])) thread_sleep_ms(20);
}

/* kabuk: kullanici alanindaki kabugu (modul "kabuk") baslatir ve bitmesini
 * bekler. Bu sirada klavyeyi o okur; cekirdek kabugu uyur. */
static void cmd_shell(int argc, char **argv) {
    (void)argc; (void)argv;
    const struct module *m = module_find("kabuk");
    if (!m) { klog(LOG_ERROR, "'kabuk' programı bulunamadı"); return; }
    const char *err = NULL;
    static const char env[] = "kabuk\0\0PWD=/\0";
    struct process *p = process_spawn(m->name, m->data, m->size, NULL, env, sizeof env, &err);
    if (!p) { klog(LOG_ERROR, "kabuk başlatılamadı: %s", err); return; }
    int code = process_wait(p->pid);
    console_set_color(CONSOLE_MUTED);
    if (code == -1) kprintf("Kabuk çöktü. ");
    kprintf("Çekirdek kabuğuna dönüldü ('kabuk' yazarak geri dönebilirsiniz).\n");
    console_set_color(CONSOLE_TEXT);
}

/* masaüstü: pencere sunucusunu baslatir (ekrani o alir) ve bitmesini bekler.
 * Oturum kapatilinca ya da cokerse cekirdek konsolu ekrani geri cizer. */
static int start_desktop(void) {
    const struct module *m = module_find("pencere");
    if (!m) { klog(LOG_ERROR, "'pencere' programı bulunamadı"); return -2; }
    const char *err = NULL;
    static const char env[] = "pencere\0\0PWD=/\0";
    struct spawn_opts opts = { .fb = true };
    struct process *p = process_spawn(m->name, m->data, m->size, &opts, env, sizeof env, &err);
    if (!p) { klog(LOG_ERROR, "masaüstü başlatılamadı: %s", err); return -2; }
    int code = process_wait(p->pid);
    console_set_color(CONSOLE_MUTED);
    if (code == -1) kprintf("Masaüstü çöktü. ");
    else kprintf("Masaüstü oturumu kapatıldı. ");
    kprintf("Geri dönmek için: masaüstü\n");
    console_set_color(CONSOLE_TEXT);
    return code;
}

static void cmd_desktop(int argc, char **argv) { (void)argc; (void)argv; start_desktop(); }

/* test-görev: cekirdek sayisinin iki kati hesaplama gorevi baslatir. Her gorev
 * hangi cekirdeklerde calistigini kaydeder: zamanlayici onlari dagitip tasir. */
static volatile int tasks_left;

static void busy_task(void *arg) {
    uint64_t id = (uint64_t)arg, rounds = 0, seen = 0;
    uint64_t end = timer_ticks() + 400;
    while (timer_ticks() < end) {
        for (volatile int k = 0; k < 1000; k++) { }
        rounds++;
        seen |= 1ull << this_cpu()->id;
    }
    char cpus[64] = "", *p = cpus;
    for (uint32_t c = 0; c < cpu_count(); c++)
        if (seen & (1ull << c)) p += snprintf(p, cpus + sizeof cpus - p, "%s%u", p == cpus ? "" : ",", c);
    kprintf("  görev %lu: %lu tur, çalıştığı çekirdekler: %s\n", id, rounds, cpus);
    __atomic_sub_fetch(&tasks_left, 1, __ATOMIC_SEQ_CST);
}

static void cmd_tasktest(int argc, char **argv) {
    (void)argc; (void)argv;
    int n = (int)cpu_count() * 2;
    kprintf("%d hesaplama görevi %u çekirdeğe dağıtılıyor (her biri 400 ms)...\n", n, cpu_count());
    tasks_left = n;
    for (int i = 0; i < n; i++) {
        char name[32];
        snprintf(name, sizeof name, "hesap-%d", i + 1);
        thread_create_kernel(name, busy_task, (void *)(uint64_t)(i + 1));
    }
    while (tasks_left > 0) thread_sleep_ms(20);
    klog(LOG_OK, "Tüm görevler bitti.");
}

static void cmd_services(int argc, char **argv) {
    (void)argc; (void)argv;
    struct service_info sv[16];
    size_t n = services_snapshot(sv, 16);
    kprintf("Açılış servisleri (gözetmen izliyor):\n");
    for (size_t i = 0; i < n; i++) {
        bool alive = sv[i].pid && process_alive(sv[i].pid);
        console_set_color(alive ? CONSOLE_GREEN : CONSOLE_RED);
        kprintf("  ● ");
        console_set_color(CONSOLE_TEXT);
        if (sv[i].pid) kprintf("%-10s süreç %-4lu yeniden başlatma: %u\n", sv[i].name, sv[i].pid, sv[i].restarts);
        else           kprintf("%-10s çalışmıyor (aygıt ya da disk yok)\n", sv[i].name);
    }
    char names[IPC_DATA_MAX + 1];
    int len = kname_list(names, sizeof names);
    if (len < 0) { klog(LOG_ERROR, "İsim sunucusuna ulaşılamadı (%d)", len); return; }
    kprintf("İsim sunucusundaki kayıtlar:");
    for (char *p = names; *p; ) {
        char *end = p; while (*end && *end != '\n') end++;
        char c = *end; *end = '\0';
        console_set_color(CONSOLE_ACCENT);
        kprintf(" %s", p);
        console_set_color(CONSOLE_TEXT);
        if (!c) break;
        p = end + 1;
    }
    kprintf("\nKlavye kesmesi (IRQ 1) sayısı: %lu\n", ipc_irq_count(1));
}

static void cmd_processes(int argc, char **argv) {
    (void)argc; (void)argv;
    static struct process_info info[64];
    size_t n = process_snapshot(info, 64);
    kprintf("  Süreç  Tutamak  Ad\n");
    for (size_t i = n; i-- > 0; ) kprintf("  %-6lu %-8d %s\n", info[i].pid, info[i].handles, info[i].name);
}

static void cmd_kill(int argc, char **argv) {
    if (argc < 2) { kprintf("Kullanım: durdur <süreç numarası>\n"); return; }
    uint64_t pid = 0;
    for (const char *c = argv[1]; *c; c++) {
        if (*c < '0' || *c > '9') { kprintf("Geçersiz numara: %s\n", argv[1]); return; }
        pid = pid * 10 + (uint64_t)(*c - '0');
    }
    int err = process_kill(NULL, pid);
    if (err == -E_SRCH) kprintf("%lu numaralı süreç yok.\n", pid);
    else kprintf("%lu numaralı süreç durduruldu.\n", pid);
}

static int kbd = -1;   /* klavye servisine gonderme tutamagi */

static void cmd_crash_driver(int argc, char **argv) {
    (void)argc; (void)argv;
    if (kbd < 0) { kprintf("Klavye sürücüsüne bağlı değilim.\n"); return; }
    kprintf("Klavye sürücüsüne 'çök' mesajı gönderiliyor...\n");
    struct ipc_msg req = { .type = KBD_TEST_CRASH, .cap = IPC_NO_HANDLE }, resp;
    int err = kipc_call(kbd, &req, &resp);
    kprintf("Cevap yerine hata geldi: %d (E_PIPE = karşı taraf yok). Gözetmen devreye girecek.\n", err);
    thread_sleep_ms(100);              /* gozetmenin mesajlari komut satirindan once gorunsun */
}

static void cmd_memtest(int argc, char **argv) {
    (void)argc; (void)argv;
    kprintf("1000 blok ayrılıp serbest bırakılıyor...\n");
    size_t before = heap_used_bytes();
    static void *blocks[1000];
    for (int i = 0; i < 1000; i++) {
        blocks[i] = kmalloc(16 + (i * 37) % 2000);
        if (!blocks[i]) { klog(LOG_ERROR, "kmalloc %d. blokta başarısız", i); return; }
        memset(blocks[i], i & 0xFF, 16);
    }
    for (int i = 0; i < 1000; i += 2) kfree(blocks[i]);   /* once ciftler, */
    for (int i = 1; i < 1000; i += 2) kfree(blocks[i]);   /* sonra tekler  */
    if (heap_used_bytes() == before) klog(LOG_OK, "Yığın testi geçti, sızıntı yok.");
    else klog(LOG_WARN, "Yığın kullanımı değişti: %lu -> %lu bayt (başka görevler de ayırıyor olabilir)",
              before, heap_used_bytes());
}

static void cmd_divide(int argc, char **argv) {
    (void)argc; (void)argv;
    kprintf("Sıfıra bölünüyor...\n");
    /* Derleyici "x / 0"i bazen bolme komutu olmadan hesaplar; bu yuzden
     * bolmeyi dogrudan islemci komutuyla (div) yaptiriyoruz. */
    uint64_t result, zero = 0;
    __asm__ volatile ("xor %%edx, %%edx\n div %1" : "=a"(result) : "r"(zero), "a"(42ull) : "rdx");
    kprintf("%lu\n", result);
}

static void cmd_pagefault(int argc, char **argv) {
    (void)argc; (void)argv;
    kprintf("Eşlenmemiş adrese yazılıyor...\n");
    *(volatile uint64_t *)0x0000123400000000ull = 42;
}

static void cmd_reboot(int argc, char **argv) {
    (void)argc; (void)argv;
    kprintf("Yeniden başlatılıyor...\n");
    timer_sleep_ms(300);
    while (inb(0x64) & 2) { }
    outb(0x64, 0xFE);                 /* klavye denetleyicisinden CPU'ya "reset" sinyali */
    halt_forever();
}

static void cmd_clear(int argc, char **argv) { (void)argc; (void)argv; console_clear(); }

struct command { const char *name; const char *help; void (*fn)(int, char **); };

static const struct command commands[] = {
    { "yardım",          "Bu listeyi gösterir",                        cmd_help },
    { "bilgi",           "Sistem bilgisi",                              cmd_info },
    { "bellek",          "Bellek kullanımı",                            cmd_memory },
    { "süre",            "Açılıştan beri geçen süre",                   cmd_uptime },
    { "çekirdekler",     "İşlemci çekirdekleri ve doluluk",             cmd_cpus },
    { "görevler",        "Çalışan görevler",                            cmd_threads },
    { "programlar",      "Çalıştırılabilir kullanıcı programları",      cmd_programs },
    { "süreçler",        "Çalışan kullanıcı süreçleri",                 cmd_processes },
    { "durdur",          "Bir süreci durdurur: durdur <numara>",       cmd_kill },
    { "pci",             "PCI aygıtları",                               cmd_pci },
    { "servisler",       "Sürücüler, servisler ve isim kayıtları",      cmd_services },
    { "çalıştır",        "Program çalıştırır: çalıştır <ad> [ad...]",   cmd_run },
    { "kabuk",           "Kullanıcı kabuğunu (diskteki programlar) açar", cmd_shell },
    { "masaüstü",        "Pencereli masaüstünü açar",                   cmd_desktop },
    { "temizle",         "Ekranı temizler (Ctrl+L)",                    cmd_clear },
    { "test-görev",      "Görevleri tüm çekirdeklere dağıtır",          cmd_tasktest },
    { "test-bellek",     "kmalloc/kfree testi",                         cmd_memtest },
    { "test-sürücü",     "Klavye sürücüsünü çökertir (yeniden başlar)",  cmd_crash_driver },
    { "test-bölme",      "Çekirdekte sıfıra bölme hatası",              cmd_divide },
    { "test-sayfa",      "Çekirdekte sayfa hatası",                     cmd_pagefault },
    { "yeniden-başlat",  "Bilgisayarı yeniden başlatır",                cmd_reboot },
};
#define COMMAND_COUNT (sizeof commands / sizeof commands[0])

static void cmd_help(int argc, char **argv) {
    (void)argc; (void)argv;
    kprintf("Komutlar:\n");
    for (size_t i = 0; i < COMMAND_COUNT; i++) {
        console_set_color(CONSOLE_ACCENT);
        kprintf("  %s", commands[i].name);
        console_set_color(CONSOLE_TEXT);
        /* hizalama: bayt degil karakter sayisina gore bosluk */
        for (size_t n = utf8_length(commands[i].name); n < 18; n++) kprintf(" ");
        kprintf("%s\n", commands[i].help);
    }
}

/* ---- Satir duzenleme ---- */

static void prompt(void) {
    console_set_color(CONSOLE_ACCENT);
    kprintf("pyos");
    console_set_color(CONSOLE_MUTED);
    kprintf(" > ");
    console_set_color(CONSOLE_TEXT);
}

static void erase_line(void) {
    for (size_t n = utf8_length(line); n; n--) console_putc('\b');
    line_len = 0; line[0] = '\0';
}

static void execute(void) {
    strncpy_safe(history, line, sizeof history);

    /* Satiri bosluklardan bolerek argumanlara ayir. */
    char *argv[MAX_ARGS];
    int argc = 0;
    for (char *p = line; *p; ) {
        while (*p == ' ') *p++ = '\0';
        if (!*p) break;
        if (argc == MAX_ARGS) { klog(LOG_ERROR, "En fazla %d kelimelik komut yazılabilir", MAX_ARGS); return; }
        argv[argc++] = p;
        while (*p && *p != ' ') p++;
    }
    if (!argc) return;

    for (size_t i = 0; i < COMMAND_COUNT; i++) {
        if (strcmp(argv[0], commands[i].name) == 0) { commands[i].fn(argc, argv); return; }
    }
    console_set_color(CONSOLE_RED);
    kprintf("Bilinmeyen komut: %s", argv[0]);
    console_set_color(CONSOLE_MUTED);
    kprintf("  ('yardım' yazın)\n");
    console_set_color(CONSOLE_TEXT);
}

static void handle_key(struct key_event *ev) {
    if (!ev->pressed) return;

    if ((ev->mods & MOD_CTRL) && (ev->key == 'l' || ev->key == 'L')) {
        console_clear(); prompt(); kprintf("%s", line); return;
    }
    switch (ev->key) {
    case KEY_ENTER:
        kprintf("\n");
        execute();
        line_len = 0; line[0] = '\0';
        prompt();
        return;
    case KEY_BACKSPACE:
        if (!line_len) return;
        do { line_len--; } while (line_len && (line[line_len] & 0xC0) == 0x80);  /* UTF-8 devam baytlari */
        line[line_len] = '\0';
        console_putc('\b');
        return;
    case KEY_UP:
        erase_line();
        strncpy_safe(line, history, sizeof line);
        line_len = strlen(line);
        kprintf("%s", line);
        return;
    case KEY_ESCAPE:
        erase_line();
        return;
    }
    if (ev->key >= KEY_SPECIAL || ev->key < ' ' || (ev->mods & MOD_CTRL)) return;

    char buf[4];
    size_t len = utf8_encode(ev->key, buf);
    if (line_len + len >= LINE_MAX) return;
    memcpy(line + line_len, buf, len);
    line_len += len;
    line[line_len] = '\0';
    console_putc(ev->key);
}

/* Siradaki tusu klavye surucusunden iste. Surucu yoksa ya da cokmusse
 * yeniden baslatilmasini bekleyip tekrar baglan. */
static void read_key(struct key_event *ev) {
    bool warned = false;
    int attempts = 0;
    for (;;) {
        if (kbd < 0) {
            kbd = kname_lookup("klavye");
            if (kbd < 0) {
                if (++attempts == 50) { klog(LOG_WARN, "Klavye sürücüsüne ulaşılamıyor, bekleniyor..."); warned = true; }
                thread_sleep_ms(20);
                continue;
            }
            if (warned) klog(LOG_OK, "Klavye sürücüsüne yeniden bağlanıldı.");
            warned = false; attempts = 0;
        }
        struct ipc_msg req = { .type = KBD_READ, .cap = IPC_NO_HANDLE }, resp;
        int err = kipc_call(kbd, &req, &resp);
        if (err == 0) {
            ev->key = (uint32_t)resp.arg[0];
            ev->mods = (uint8_t)resp.arg[1];
            ev->pressed = resp.arg[2] != 0;
            return;
        }
        ipc_close(&kernel_handles, kbd);      /* surucu gitti: baglantiyi birak */
        kbd = -1;
    }
}

void kshell_main(void *arg) {
    (void)arg;
    console_set_cursor_visible(true);

    /* Disk ve dosya sunucusu hazirsa dogrudan kullanici kabuguna gec. Disk
     * yoksa (ya da bulunamazsa) cekirdek kabugunda kal. */
    int fs = -1;
    for (int i = 0; i < 150 && fs < 0; i++) {
        fs = kname_lookup("dosya");
        if (fs < 0) thread_sleep_ms(20);
    }
    if (fs >= 0) {
        ipc_close(&kernel_handles, fs);
        kprintf("\n");
        start_desktop();
        cmd_shell(0, NULL);
    } else {
        console_set_color(CONSOLE_MUTED);
        kprintf("\nDisk bulunamadı: çekirdek kabuğu açılıyor.\n");
    }
    console_set_color(CONSOLE_MUTED);
    kprintf("\nÇekirdek kabuğu hazır. Komutları görmek için 'yardım' yazın.\n\n");
    prompt();

    for (;;) {
        struct key_event ev;
        read_key(&ev);                 /* klavye surucusu cevap verene kadar uyu */
        handle_key(&ev);
    }
}

#include <kshell.h>
#include <keyboard.h>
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

#define LINE_MAX 256

static char line[LINE_MAX];
static char history[LINE_MAX];
static size_t line_len;

/* ---- Komutlar ---- */

static void cmd_help(void);

static void cmd_info(void) {
    uint32_t r[12];
    char brand[49] = {0};
    cpuid(0x80000002, 0, &r[0], &r[1], &r[2],  &r[3]);
    cpuid(0x80000003, 0, &r[4], &r[5], &r[6],  &r[7]);
    cpuid(0x80000004, 0, &r[8], &r[9], &r[10], &r[11]);
    memcpy(brand, r, 48);
    const char *b = brand; while (*b == ' ') b++;

    kprintf("İşletim sistemi : PyOs ++ 0.2 (aşama 2)\n");
    kprintf("İşlemci         : %s\n", b);
    kprintf("Ekran           : %ux%u piksel\n", fb_width(), fb_height());
    kprintf("Bellek          : %lu MiB\n", pmm_total_pages() * PAGE_SIZE / (1024 * 1024));
    kprintf("Klavye düzeni   : Türkçe Q\n");
}

static void cmd_memory(void) {
    uint64_t total = pmm_total_pages(), used = pmm_used_pages();
    kprintf("Fiziksel bellek : %lu / %lu KiB kullanımda (%lu sayfa boş)\n",
            used * 4, total * 4, total - used);
    kprintf("Sayfa tabloları : %lu tablo (%lu KiB)\n", vmm_page_table_count(), vmm_page_table_count() * 4);
    kprintf("Çekirdek yığını : %lu / %lu bayt kullanımda\n", heap_used_bytes(), heap_total_bytes());
}

static void cmd_uptime(void) {
    uint64_t ms = timer_ticks();
    kprintf("Açılıştan beri %lu dk %lu sn %lu ms geçti.\n", ms / 60000, (ms / 1000) % 60, ms % 1000);
}

static void cmd_memtest(void) {
    kprintf("1000 blok ayrılıp serbest bırakılıyor...\n");
    size_t before = heap_used_bytes();
    void *blocks[1000];
    for (int i = 0; i < 1000; i++) {
        blocks[i] = kmalloc(16 + (i * 37) % 2000);
        if (!blocks[i]) { klog(LOG_ERROR, "kmalloc %d. blokta başarısız", i); return; }
        memset(blocks[i], i & 0xFF, 16);
    }
    for (int i = 0; i < 1000; i += 2) kfree(blocks[i]);   /* once ciftler, */
    for (int i = 1; i < 1000; i += 2) kfree(blocks[i]);   /* sonra tekler  */
    if (heap_used_bytes() == before) klog(LOG_OK, "Yığın testi geçti, sızıntı yok.");
    else klog(LOG_ERROR, "Sızıntı: %lu bayt geri dönmedi", heap_used_bytes() - before);
}

static void cmd_divide(void) {
    kprintf("Sıfıra bölünüyor...\n");
    /* Derleyici "x / 0"i bazen bolme komutu olmadan hesaplar; bu yuzden
     * bolmeyi dogrudan islemci komutuyla (div) yaptiriyoruz. */
    uint64_t result, zero = 0;
    __asm__ volatile ("xor %%edx, %%edx\n div %1" : "=a"(result) : "r"(zero), "a"(42ull) : "rdx");
    kprintf("%lu\n", result);
}

static void cmd_pagefault(void) {
    kprintf("Eşlenmemiş adrese yazılıyor...\n");
    *(volatile uint64_t *)0x0000123400000000ull = 42;
}

static void cmd_reboot(void) {
    kprintf("Yeniden başlatılıyor...\n");
    timer_sleep_ms(300);
    while (inb(0x64) & 2) { }
    outb(0x64, 0xFE);                 /* klavye denetleyicisinden CPU'ya "reset" sinyali */
    halt_forever();
}

static void cmd_clear(void) { console_clear(); }

struct command { const char *name; const char *help; void (*fn)(void); };

static const struct command commands[] = {
    { "yardım",          "Bu listeyi gösterir",                       cmd_help },
    { "bilgi",           "Sistem bilgisi",                             cmd_info },
    { "bellek",          "Bellek kullanımı",                           cmd_memory },
    { "süre",            "Açılıştan beri geçen süre",                  cmd_uptime },
    { "temizle",         "Ekranı temizler (Ctrl+L)",                   cmd_clear },
    { "test-bellek",     "kmalloc/kfree testi",                        cmd_memtest },
    { "test-bölme",      "Sıfıra bölme hatası oluşturur",              cmd_divide },
    { "test-sayfa",      "Sayfa hatası oluşturur",                     cmd_pagefault },
    { "yeniden-başlat",  "Bilgisayarı yeniden başlatır",               cmd_reboot },
};
#define COMMAND_COUNT (sizeof commands / sizeof commands[0])

static void cmd_help(void) {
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
    char *cmd = line;
    while (*cmd == ' ') cmd++;
    size_t n = strlen(cmd);
    while (n && cmd[n - 1] == ' ') cmd[--n] = '\0';
    if (!*cmd) return;

    strncpy_safe(history, cmd, sizeof history);
    for (size_t i = 0; i < COMMAND_COUNT; i++) {
        if (strcmp(cmd, commands[i].name) == 0) { commands[i].fn(); return; }
    }
    console_set_color(CONSOLE_RED);
    kprintf("Bilinmeyen komut: %s", cmd);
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

void kshell_run(void) {
    console_set_color(CONSOLE_MUTED);
    kprintf("\nÇekirdek kabuğu hazır. Komutları görmek için 'yardım' yazın.\n\n");
    console_set_cursor_visible(true);
    prompt();

    for (;;) {
        struct key_event ev;
        while (keyboard_read(&ev)) handle_key(&ev);
        cpu_wait();                    /* bir sonraki kesmeye kadar uyu */
    }
}

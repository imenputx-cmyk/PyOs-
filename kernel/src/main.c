/* main.c - PyOs ++ cekirdeginin giris noktasi.
 *
 * Bilgisayar acilinca once Limine bootloader'i calisir. Limine:
 *   1. islemciyi 64-bit moda gecirir,
 *   2. cekirdegimizi bellege yukler,
 *   3. asagidaki "istek" (request) yapilarini okuyup cevaplarini doldurur,
 *   4. kmain() fonksiyonumuzu cagirir.
 */
#include <random.h>
#include <stdint.h>
#include <stddef.h>
#include <limine.h>
#include <serial.h>
#include <fb.h>
#include <console.h>
#include <kprintf.h>
#include <gdt.h>
#include <interrupts.h>
#include <pic.h>
#include <timer.h>
#include <ipc.h>
#include <services.h>
#include <pci.h>
#include <rtc.h>
#include <pmm.h>
#include <vmm.h>
#include <heap.h>
#include <mm.h>
#include <panic.h>
#include <kshell.h>
#include <cpu.h>
#include <io.h>
#include <smp.h>
#include <acpi.h>
#include <apic.h>
#include <sched.h>
#include <syscall.h>
#include <modules.h>

/* ---- Limine'e istekler: ozel bir bolume konur ki Limine bulabilsin ---- */
__attribute__((used, section(".limine_requests")))
static volatile LIMINE_BASE_REVISION(3);

__attribute__((used, section(".limine_requests")))
static volatile struct limine_framebuffer_request framebuffer_request = { .id = LIMINE_FRAMEBUFFER_REQUEST };

__attribute__((used, section(".limine_requests")))
static volatile struct limine_memmap_request memmap_request = { .id = LIMINE_MEMMAP_REQUEST };

__attribute__((used, section(".limine_requests")))
static volatile struct limine_hhdm_request hhdm_request = { .id = LIMINE_HHDM_REQUEST };

__attribute__((used, section(".limine_requests")))
static volatile struct limine_kernel_address_request kaddr_request = { .id = LIMINE_KERNEL_ADDRESS_REQUEST };

__attribute__((used, section(".limine_requests")))
static volatile struct limine_smp_request smp_request = { .id = LIMINE_SMP_REQUEST };

__attribute__((used, section(".limine_requests")))
static volatile struct limine_rsdp_request rsdp_request = { .id = LIMINE_RSDP_REQUEST };

__attribute__((used, section(".limine_requests")))
static volatile struct limine_module_request module_request = { .id = LIMINE_MODULE_REQUEST };

__attribute__((used, section(".limine_requests_start")))
static volatile LIMINE_REQUESTS_START_MARKER;

__attribute__((used, section(".limine_requests_end")))
static volatile LIMINE_REQUESTS_END_MARKER;

/* ---- Arayuz ---- */
#define COL_BG    RGB(0x16, 0x18, 0x1d)
#define COL_CARD  RGB(0x1f, 0x22, 0x29)

static void draw_frame(void) {
    uint32_t w = fb_width(), h = fb_height();
    fb_fill_rect(0, 0, w, h, COL_BG);

    /* ust cubuk */
    fb_fill_round_rect(16, 14, 10, 10, 5, CONSOLE_ACCENT);
    fb_draw_text(36, 11, "PyOs ++", CONSOLE_TEXT, 1);
    const char *right = "aşama 6 · masaüstü";
    fb_draw_text(w - 20 - fb_text_width(right, 1), 11, right, CONSOLE_MUTED, 1);

    /* konsol karti */
    fb_fill_round_rect(16, 40, w - 32, h - 56, 14, COL_CARD);
}

static void draw_desktop(void) {
    draw_frame();
    console_init(36, 58, fb_width() - 72, fb_height() - 92, COL_CARD);
}

/* Pencere sunucusu ekrani biraktiginda (cikti ya da coktu) */
void screen_restore(void) {
    fb_restore_boot_mode();                /* konsol acilis cozunurlugunde cizer */
    console_set_suspended(false);
    draw_frame();
    console_redraw();
}

static void require(const volatile void *response, const char *what) {
    if (!response) {
        serial_write("[PyOs++] HATA: Limine cevap vermedi: ");
        serial_write(what);
        serial_write("\n");
        halt_forever();
    }
}

void kmain(void) {
    serial_init();
    serial_write("\n[PyOs++] Cekirdek basladi.\n");

    if (!LIMINE_BASE_REVISION_SUPPORTED) {
        serial_write("[PyOs++] HATA: Limine protokol surumu desteklenmiyor.\n");
        halt_forever();
    }
    require(framebuffer_request.response, "ekran");
    require(memmap_request.response, "bellek haritasi");
    require(hhdm_request.response, "HHDM");
    require(kaddr_request.response, "cekirdek adresi");
    require(smp_request.response, "SMP");
    require(rsdp_request.response, "ACPI RSDP");

    hhdm_offset = hhdm_request.response->offset;
    fb_init(framebuffer_request.response->framebuffers[0]);
    draw_desktop();

    console_set_color(CONSOLE_TEXT);
    kprintf("PyOs ++ 0.6 başlıyor...\n\n");

    /* 1) Bu cekirdegin kimligi (GS), GDT/TSS ve kesme tablosu */
    smp_init_bsp(smp_request.response->bsp_lapic_id);
    klog(LOG_OK, "GDT ve TSS yüklendi (çekirdek başına ayrı)");
    idt_init();
    panic_init();
    klog(LOG_OK, "Kesme tablosu (IDT) yüklendi: 256 vektör");

    /* 2) Bellek */
    pmm_init(memmap_request.response);
    klog(LOG_OK, "Fiziksel bellek: %lu MiB kullanılabilir",
         pmm_total_pages() * PAGE_SIZE / (1024 * 1024));
    vmm_init(memmap_request.response, kaddr_request.response);
    klog(LOG_OK, "Kendi sayfa tablolarımıza geçildi (%lu tablo)", vmm_page_table_count());
    heap_init();
    klog(LOG_OK, "Çekirdek yığını (kmalloc) hazır");

    /* 3) Kesme denetleyicileri: once eski PIC ile PIT'i calistirip LAPIC
     *    zamanlayicisini olcuyoruz, sonra APIC'e geciyoruz. */
    acpi_init((uint64_t)rsdp_request.response->address);
    pic_init();
    timer_init();
    interrupts_enable();
    lapic_init();
    lapic_timer_calibrate();
    interrupts_disable();
    ioapic_init();
    klog(LOG_OK, "APIC hazır: %u IOAPIC, eski PIC kapatıldı", acpi_ioapic_count);

    /* 4) Gorevler, sistem cagrilari, programlar */
    sched_init();
    syscall_init();
    ipc_init();
    modules_init(module_request.response);
    klog(LOG_OK, "Zamanlayıcı, sistem çağrıları ve IPC hazır, %lu program yüklü", module_count());
    rtc_init();
    entropy_init();
    pci_init();
    klog(LOG_OK, "PCI veri yolunda %lu aygıt bulundu", pci_count());

    /* 5) Saat artik bu cekirdegin LAPIC zamanlayicisindan geliyor. Diger
     *    cekirdekleri uyandir ve hazir olmalarini bekle. */
    lapic_timer_start();
    interrupts_enable();
    smp_start_aps(smp_request.response);
    klog(LOG_OK, "%u işlemci çekirdeği çalışıyor", cpu_count());

    /* 6) Mikrocekirdek servisleri: isim sunucusu ve suruculer kullanici alaninda */
    services_start();
    thread_create_kernel("kabuk", kshell_main, NULL);
    serial_write("[PyOs++] Acilis tamamlandi.\n");

    /* Bu cekirdek de artik bos goreve donusur; isleri zamanlayici dagitir. */
    sched_start_cpu();
}

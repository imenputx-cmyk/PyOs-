/* main.c - PyOs ++ cekirdeginin giris noktasi.
 *
 * Bilgisayar acilinca once Limine bootloader'i calisir. Limine:
 *   1. islemciyi 64-bit moda gecirir,
 *   2. cekirdegimizi bellege yukler,
 *   3. asagidaki "istek" (request) yapilarini okuyup cevaplarini doldurur,
 *   4. kmain() fonksiyonumuzu cagirir.
 */
#include <stdint.h>
#include <stddef.h>
#include <limine.h>
#include <serial.h>
#include <fb.h>
#include <io.h>

/* ---- Limine'e istekler: ozel bir bolume (section) koyulur ki Limine bulabilsin ---- */
__attribute__((used, section(".limine_requests")))
static volatile LIMINE_BASE_REVISION(3);

__attribute__((used, section(".limine_requests")))
static volatile struct limine_framebuffer_request framebuffer_request = {
    .id = LIMINE_FRAMEBUFFER_REQUEST,
    .revision = 0,
};

__attribute__((used, section(".limine_requests_start")))
static volatile LIMINE_REQUESTS_START_MARKER;

__attribute__((used, section(".limine_requests_end")))
static volatile LIMINE_REQUESTS_END_MARKER;

/* ---- Renk paleti (modern / minimal) ---- */
#define COL_BG      RGB(0x16, 0x18, 0x1d)
#define COL_CARD    RGB(0x22, 0x25, 0x2c)
#define COL_ACCENT  RGB(0x5b, 0x8c, 0xff)
#define COL_TEXT    RGB(0xec, 0xee, 0xf2)
#define COL_MUTED   RGB(0x8a, 0x90, 0x9c)

static void draw_centered(uint32_t y, const char *s, uint32_t color, uint32_t scale) {
    fb_draw_text((fb_width() - fb_text_width(s, scale)) / 2, y, s, color, scale);
}

void kmain(void) {
    serial_init();
    serial_write("[PyOs++] Cekirdek basladi.\n");

    if (!LIMINE_BASE_REVISION_SUPPORTED) {
        serial_write("[PyOs++] HATA: Limine protokol surumu desteklenmiyor.\n");
        halt_forever();
    }
    if (framebuffer_request.response == NULL || framebuffer_request.response->framebuffer_count < 1) {
        serial_write("[PyOs++] HATA: Ekran (framebuffer) bulunamadi.\n");
        halt_forever();
    }

    fb_init(framebuffer_request.response->framebuffers[0]);
    serial_write("[PyOs++] Ekran hazir.\n");

    /* Arka plan */
    fb_fill_rect(0, 0, fb_width(), fb_height(), COL_BG);

    /* Ortada yuvarlak koseli bir kart */
    uint32_t cw = 560, ch = 240;
    uint32_t cx = (fb_width() - cw) / 2, cy = (fb_height() - ch) / 2;
    fb_fill_round_rect(cx, cy, cw, ch, 18, COL_CARD);
    fb_fill_round_rect(cx + 40, cy + 40, 48, 6, 3, COL_ACCENT);

    draw_centered(cy + 70,  "Merhaba PyOs ++", COL_TEXT, 3);
    draw_centered(cy + 150, "Asama 1: cekirdek calisiyor", COL_MUTED, 1);
    draw_centered(cy + 172, "x86_64  |  Limine  |  C", COL_MUTED, 1);

    serial_write("[PyOs++] Karsilama ekrani cizildi. Sistem bekliyor.\n");
    halt_forever();
}

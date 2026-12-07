#include <fb.h>
#include <font.h>
#include <utf8.h>
#include <limine.h>
#include <mm.h>
#include <io.h>
#include <pyos/syscalls.h>

static uint8_t  *fb_addr;
static uint32_t  fb_w, fb_h, fb_pitch;   /* pitch: bir satirin bayt cinsinden uzunlugu */
static uint32_t  boot_w, boot_h, boot_pitch;
static bool      bga;                    /* Bochs VBE karti var mi */

/* Bochs Graphics Adapter (QEMU "std" VGA, Bochs, VirtualBox): iki G/C portu
 * ile cozunurluk ayarlanir. Once yazmacin numarasi, sonra degeri yazilir. */
#define BGA_INDEX       0x01CE
#define BGA_DATA        0x01CF
#define BGA_ID          0
#define BGA_XRES        1
#define BGA_YRES        2
#define BGA_BPP         3
#define BGA_ENABLE      4
#define BGA_VIRT_WIDTH  6
#define BGA_X_OFFSET    8
#define BGA_Y_OFFSET    9
#define BGA_VIDEO_MEM   0x0A             /* 64 KiB birimiyle ekran bellegi */
#define BGA_ENABLED     0x01
#define BGA_LFB         0x40             /* dogrusal ekran bellegi */
#define BGA_NOCLEAR     0x80             /* mod degisirken bellegi silme */

static void     bga_write(uint16_t i, uint16_t v) { outw(BGA_INDEX, i); outw(BGA_DATA, v); }
static uint16_t bga_read(uint16_t i)              { outw(BGA_INDEX, i); return inw(BGA_DATA); }

void fb_init(struct limine_framebuffer *fb) {
    fb_addr  = fb->address;
    fb_w     = (uint32_t)fb->width;
    fb_h     = (uint32_t)fb->height;
    fb_pitch = (uint32_t)fb->pitch;
    boot_w = fb_w; boot_h = fb_h; boot_pitch = fb_pitch;
    uint16_t id = bga_read(BGA_ID);
    /* Kart bu modda mi calisiyor? (baska kartta portlar 0xFFFF okunur) */
    bga = id >= 0xB0C0 && id <= 0xB0C5 && fb->bpp == 32 &&
          bga_read(BGA_XRES) == fb_w && bga_read(BGA_YRES) == fb_h;
}

bool fb_can_set_mode(void) { return bga; }

static int bga_set(uint32_t w, uint32_t h) {
    bga_write(BGA_ENABLE, 0);
    bga_write(BGA_XRES, (uint16_t)w);
    bga_write(BGA_YRES, (uint16_t)h);
    bga_write(BGA_BPP, 32);
    bga_write(BGA_ENABLE, BGA_ENABLED | BGA_LFB);
    bga_write(BGA_X_OFFSET, 0);
    bga_write(BGA_Y_OFFSET, 0);
    if (bga_read(BGA_XRES) != w || bga_read(BGA_YRES) != h) return -E_INVAL;
    fb_w = w; fb_h = h;
    fb_pitch = (uint32_t)bga_read(BGA_VIRT_WIDTH) * 4;
    if (fb_pitch < w * 4) fb_pitch = w * 4;
    return 0;
}

int fb_set_mode(uint32_t w, uint32_t h) {
    if (!bga) return -E_NOSYS;
    if (w < 640 || h < 480 || w > 4096 || h > 4096 || (w & 7)) return -E_INVAL;
    uint64_t vram = (uint64_t)bga_read(BGA_VIDEO_MEM) * 64 * 1024;
    if (vram && (uint64_t)w * h * 4 > vram) return -E_INVAL;     /* ekran bellegi yetmez */
    uint32_t ow = fb_w, oh = fb_h;
    int r = bga_set(w, h);
    if (r < 0) bga_set(ow, oh);                                  /* kart kabul etmedi: eskiye don */
    return r;
}

void fb_restore_boot_mode(void) {
    if (!bga || (fb_w == boot_w && fb_h == boot_h)) return;
    if (bga_set(boot_w, boot_h) < 0 || fb_pitch != boot_pitch) {
        fb_w = boot_w; fb_h = boot_h; fb_pitch = boot_pitch;
    }
}

uint32_t fb_width(void)  { return fb_w; }
uint32_t fb_height(void) { return fb_h; }
uint32_t fb_stride(void) { return fb_pitch; }
uint64_t fb_phys(void)   { return virt_to_phys_hhdm(fb_addr); }

void fb_put_pixel(uint32_t x, uint32_t y, uint32_t color) {
    if (x >= fb_w || y >= fb_h) return;
    *(volatile uint32_t *)(fb_addr + y * fb_pitch + x * 4) = color;
}

void fb_fill_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color) {
    if (x >= fb_w || y >= fb_h) return;
    if (x + w > fb_w) w = fb_w - x;
    if (y + h > fb_h) h = fb_h - y;
    for (uint32_t j = 0; j < h; j++) {
        volatile uint32_t *row = (volatile uint32_t *)(fb_addr + (y + j) * fb_pitch) + x;
        for (uint32_t i = 0; i < w; i++) row[i] = color;
    }
}

/* Yuvarlak koseli dikdortgen: modern/minimal gorunumun temel tasi. */
void fb_fill_round_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t r, uint32_t color) {
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    /* Orta kisim ve kenarlar dikdortgen, sadece 4 kose daire parcasi. */
    fb_fill_rect(x, y + r, w, h - 2 * r, color);
    for (uint32_t j = 0; j < r; j++) {
        /* Bu satirda koseden ne kadar iceri girmemiz gerektigini hesapla. */
        int32_t dy = (int32_t)r - (int32_t)j - 1;
        uint32_t inset = 0;
        while (inset < r) {
            int32_t dx = (int32_t)r - (int32_t)inset - 1;
            if (dx * dx + dy * dy <= (int32_t)(r * r)) break;
            inset++;
        }
        fb_fill_rect(x + inset, y + j,         w - 2 * inset, 1, color);
        fb_fill_rect(x + inset, y + h - 1 - j, w - 2 * inset, 1, color);
    }
}

void fb_draw_glyph(uint32_t x, uint32_t y, uint32_t cp, uint32_t fg, uint32_t bg, uint32_t scale) {
    const uint8_t *glyph = font_glyph(cp);
    for (uint32_t row = 0; row < FONT_H; row++) {
        for (uint32_t col = 0; col < FONT_W; col++) {
            uint32_t on = glyph[row] & (0x80 >> col);
            if (!on && bg == FB_TRANSPARENT) continue;
            uint32_t c = on ? fg : bg;
            if (scale == 1) fb_put_pixel(x + col, y + row, c);
            else fb_fill_rect(x + col * scale, y + row * scale, scale, scale, c);
        }
    }
}

void fb_draw_text(uint32_t x, uint32_t y, const char *s, uint32_t color, uint32_t scale) {
    while (*s) {
        fb_draw_glyph(x, y, utf8_decode(&s), color, FB_TRANSPARENT, scale);
        x += FONT_W * scale;
    }
}

uint32_t fb_text_width(const char *s, uint32_t scale) {
    return (uint32_t)utf8_length(s) * FONT_W * scale;
}

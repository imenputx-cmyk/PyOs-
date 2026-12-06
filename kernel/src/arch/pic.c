#include <pic.h>
#include <io.h>

#define PIC1_CMD  0x20
#define PIC1_DATA 0x21
#define PIC2_CMD  0xA0
#define PIC2_DATA 0xA1

static inline void io_wait(void) { outb(0x80, 0); }

void pic_init(void) {
    /* PIC varsayilan olarak kesmeleri 0-15 vektorlerine gonderir; bunlar
     * islemcinin istisnalariyla cakisir. Onlari 32-47'ye tasiyoruz. */
    outb(PIC1_CMD, 0x11);  io_wait();
    outb(PIC2_CMD, 0x11);  io_wait();
    outb(PIC1_DATA, 0x20); io_wait();   /* ana PIC  -> 32-39 */
    outb(PIC2_DATA, 0x28); io_wait();   /* yan PIC  -> 40-47 */
    outb(PIC1_DATA, 4);    io_wait();   /* yan PIC 2. hatta bagli */
    outb(PIC2_DATA, 2);    io_wait();
    outb(PIC1_DATA, 1);    io_wait();   /* 8086 modu */
    outb(PIC2_DATA, 1);    io_wait();
    outb(PIC1_DATA, 0xFF);              /* simdilik tum hatlar kapali */
    outb(PIC2_DATA, 0xFF);
}

void pic_unmask(uint8_t irq) {
    if (irq >= 8) {
        outb(PIC2_DATA, inb(PIC2_DATA) & ~(1 << (irq - 8)));
        irq = 2;                        /* yan PIC'e giden hatti da ac */
    }
    outb(PIC1_DATA, inb(PIC1_DATA) & ~(1 << irq));
}

void pic_mask(uint8_t irq) {
    if (irq >= 8) outb(PIC2_DATA, inb(PIC2_DATA) | (1 << (irq - 8)));
    else          outb(PIC1_DATA, inb(PIC1_DATA) | (1 << irq));
}

void pic_eoi(uint8_t irq) {
    if (irq >= 8) outb(PIC2_CMD, 0x20);
    outb(PIC1_CMD, 0x20);
}

/* IRQ 7 ve 15 bazen "hayalet" olarak gelir: gercek bir kesme yoktur. */
bool pic_is_spurious(uint8_t irq) {
    if (irq != 7 && irq != 15) return false;
    uint16_t port = irq == 7 ? PIC1_CMD : PIC2_CMD;
    outb(port, 0x0B);                   /* "su an islenen kesmeler" yazmacini oku */
    if (inb(port) & 0x80) return false;
    if (irq == 15) outb(PIC1_CMD, 0x20); /* ana PIC yine de EOI bekler */
    return true;
}

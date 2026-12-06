#include <serial.h>
#include <io.h>

#define COM1 0x3F8

void serial_init(void) {
    outb(COM1 + 1, 0x00);   /* kesmeleri kapat                 */
    outb(COM1 + 3, 0x80);   /* hiz ayari modunu ac (DLAB)      */
    outb(COM1 + 0, 0x01);   /* bolen = 1 -> 115200 baud        */
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03);   /* 8 bit, paritesiz, 1 stop biti   */
    outb(COM1 + 2, 0xC7);   /* FIFO tamponunu ac ve temizle    */
    outb(COM1 + 4, 0x0B);   /* hazir sinyallerini ver          */
}

void serial_putc(char c) {
    if (c == '\n') serial_putc('\r');
    while ((inb(COM1 + 5) & 0x20) == 0) { }  /* gonderim tamponu bosalsin */
    outb(COM1, (uint8_t)c);
}

void serial_write(const char *s) {
    while (*s) serial_putc(*s++);
}

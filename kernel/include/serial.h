/* serial.h - COM1 seri portu. Ekran calismasa bile mesajlarimizi
 * QEMU uzerinden terminale yazdirir: en iyi hata ayiklama aracimiz. */
#pragma once
void serial_init(void);
void serial_putc(char c);
void serial_write(const char *s);

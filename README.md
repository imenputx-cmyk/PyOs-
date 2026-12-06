# PyOs ++

x86_64 için, C ile sıfırdan yazılan, mikroçekirdek tabanlı bir masaüstü işletim sistemi.

![Aşama 1 ekran görüntüsü](ekran-asama1.png)

## Derleme ve çalıştırma

Gerekenler (Ubuntu/Debian):

```sh
sudo apt install build-essential nasm xorriso qemu-system-x86 git
```

```sh
make        # çekirdeği ve build/pyos.iso kalıbını derler (Limine'ı ilk seferde indirir)
make run    # QEMU'da çalıştırır; çekirdek mesajları terminalde görünür
make clean  # derleme çıktılarını siler
```

## Klasör yapısı

| Yol | Ne işe yarar |
|---|---|
| `kernel/src/main.c` | Çekirdeğin giriş noktası (`kmain`) |
| `kernel/src/serial.c` | COM1 seri portu: hata ayıklama mesajları |
| `kernel/src/fb.c` | Ekrana piksel, dikdörtgen ve yazı çizme |
| `kernel/src/font.c` | 8x16 bitmap font (X11 "Fixed", kamu malı) |
| `kernel/src/string.c` | Çekirdeğin kendi `memcpy`/`memset` gibi fonksiyonları |
| `kernel/linker.ld` | Çekirdeğin bellekteki yerleşimi |
| `limine.conf` | Bootloader ayarları |
| `tools/psf2c.py` | Konsol fontunu C dizisine çeviren araç |

## Yol haritası

- [x] **Aşama 1:** Limine ile açılış, ekran ve seri port
- [ ] **Aşama 2:** GDT, kesmeler (IDT), bellek yönetimi, PS/2 klavye
- [ ] **Aşama 3:** Zamanlayıcı, süreçler, kullanıcı modu, SMP
- [ ] **Aşama 4:** Mikroçekirdeğe geçiş: IPC ve kullanıcı alanında sürücüler
- [ ] **Aşama 5:** AHCI disk, FAT32, kabuk
- [ ] **Aşama 6:** Fare, pencere yöneticisi, terminal, dosya yöneticisi, editör, oyun
- [ ] **Aşama 7:** USB, NVMe, ses, ağ (lwIP)

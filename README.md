# PyOs ++

x86_64 için, C ile sıfırdan yazılan, mikroçekirdek tabanlı bir masaüstü işletim sistemi.

![Aşama 2: çekirdek kabuğu](docs/ekran-asama2.png)

Şu an çalışanlar: 64-bit çekirdek, kendi sayfa tabloları, fiziksel bellek yöneticisi, `kmalloc`,
kesmeler ve işlemci istisnaları, 1000 Hz zamanlayıcı, Türkçe Q PS/2 klavye, Türkçe karakter
destekli metin konsolu ve komutları denemek için küçük bir çekirdek kabuğu.

## Derleme ve çalıştırma

Gerekenler (Ubuntu/Debian):

```sh
sudo apt install build-essential nasm xorriso qemu-system-x86 git ovmf python3-pil
```

```sh
make        # çekirdeği ve build/pyos.iso kalıbını derler (Limine'ı ilk seferde indirir)
make run        # QEMU'da çalıştırır (BIOS); çekirdek mesajları terminalde görünür
make run-uefi   # QEMU'da UEFI ile çalıştırır
make test       # otomatik deneme: açılır, komut yazar, ekran görüntüsü alır
make clean      # derleme çıktılarını siler
```

## Çekirdek kabuğu komutları

`yardım`, `bilgi`, `bellek`, `süre`, `temizle` (Ctrl+L), `test-bellek`, `test-bölme`,
`test-sayfa`, `yeniden-başlat`. ↑ tuşu son komutu geri getirir, Esc satırı siler.

`test-bölme` ve `test-sayfa` bilerek bir hata oluşturur; çekirdek bunu yakalayıp
hata ekranını gösterir:

![Hata ekranı](docs/ekran-panik.png)

## Klasör yapısı

| Yol | Ne işe yarar |
|---|---|
| `kernel/src/main.c` | Giriş noktası (`kmain`): tüm parçaları sırayla başlatır |
| `kernel/src/kshell.c` | Çekirdek içi deneme kabuğu |
| `kernel/src/arch/gdt.c` | GDT ve TSS: çekirdek/kullanıcı ayrımı, acil durum yığını |
| `kernel/src/arch/idt.c` | Kesme tablosu ve kesmeleri ilgili fonksiyona yönlendirme |
| `kernel/src/arch/interrupts.asm` | 256 kesme girişi: yazmaçları kaydedip C'ye geçer |
| `kernel/src/arch/pic.c` | 8259 kesme denetleyicisi |
| `kernel/src/arch/pit.c` | Zamanlayıcı (1000 Hz) |
| `kernel/src/arch/panic.c` | Kurtarılamaz hatalarda hata ekranı |
| `kernel/src/mm/pmm.c` | Fiziksel bellek: 4 KiB sayfaları bit haritasıyla izler |
| `kernel/src/mm/vmm.c` | Sanal bellek: 4 seviyeli sayfa tabloları, bölüm izinleri |
| `kernel/src/mm/heap.c` | `kmalloc` / `kfree` |
| `kernel/src/drivers/keyboard.c` | PS/2 klavye, Türkçe Q düzeni |
| `kernel/src/drivers/console.c` | Kaydırılabilir metin konsolu |
| `kernel/src/drivers/fb.c` | Ekrana piksel, dikdörtgen ve yazı çizme |
| `kernel/src/drivers/serial.c` | COM1 seri portu: hata ayıklama mesajları |
| `kernel/src/drivers/font.c` | 8x16 bitmap font, Türkçe karakterler dahil (otomatik üretildi) |
| `kernel/src/lib/` | `kprintf`, `memcpy`, UTF-8 gibi yardımcılar |
| `kernel/include/spinlock.h` | Çok çekirdek için kilit |
| `kernel/linker.ld` | Çekirdeğin bellekteki yerleşimi |
| `tools/psf2c.py` | Konsol fontunu C koduna çevirir |
| `tools/qemu_test.py` | QEMU'yu açıp Türkçe metin yazdıran ve ekran görüntüsü alan test aracı |

## Yol haritası

- [x] **Aşama 1:** Limine ile açılış, ekran ve seri port
- [x] **Aşama 2:** GDT, kesmeler (IDT), bellek yönetimi, PS/2 klavye
- [ ] **Aşama 3:** APIC, SMP (tüm çekirdekler), çok görevlilik, kullanıcı modu, sistem çağrıları
- [ ] **Aşama 4:** Mikroçekirdeğe geçiş: IPC ve kullanıcı alanında sürücüler
- [ ] **Aşama 5:** AHCI disk, FAT32, kabuk
- [ ] **Aşama 6:** Fare, pencere yöneticisi, terminal, dosya yöneticisi, editör, oyun
- [ ] **Aşama 7:** USB, NVMe, ses, ağ (lwIP)

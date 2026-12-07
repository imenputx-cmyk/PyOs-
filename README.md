# PyOs ++

x86_64 için, C ile sıfırdan yazılan, mikroçekirdek tabanlı, çok çekirdekli bir masaüstü işletim sistemi.

![Aşama 5: diskteki FAT32 dosya sistemi ve kullanıcı kabuğu](docs/ekran-asama5.png)

Şu an çalışanlar:

- **Disk ve dosyalar (aşama 5):**
  - PCI veri yolu taranır.
  - `ahci` SATA disk sürücüsü kullanıcı alanında çalışır. Diske DMA ile, MSI kesmeleriyle erişir
    (QEMU'da ~300 MiB/s okuma).
  - `dosya` sunucusu FAT32 okur ve yazar: uzun ve Türkçe dosya adları, klasörler, yeniden adlandırma.
  - Programlar POSIX'e benzer `open/read/write/lseek/stat/mkdir/opendir...` fonksiyonlarını kullanır.
- **Kabuk (`kabuk`):**
  - Açılışta disk varsa kendiliğinden başlar.
  - `ls`, `cd`, `cat`, `cp`, `mv`, `rm`, `mkdir`, `>` ve `>>` yönlendirme.
  - `/bin` klasöründeki programları argümanlarıyla diskten yükleyip çalıştırır.
  - Satır düzenleme, komut geçmişi (↑/↓) ve Tab ile tamamlama.
- **Paylaşılan bellek:** Süreçler birbirine bellek nesnesi gönderebilir. Disk verisi bu sayede
  kopyalanmadan doğrudan programın tamponuna gelir.
- **Mikroçekirdek:** Çekirdek sadece temel işleri yapar: bellek, görevler, kesmeler ve mesajlaşma.
  Sürücüler ve servisler kullanıcı alanında sıradan programlar olarak çalışır.
- **Mesajlaşma (IPC):** Programlar birbirine **port**lar üzerinden mesaj gönderir. Bir mesaj,
  başka bir portu kullanma hakkını (tutamak) da taşıyabilir. İstek/cevap çağrısı tek sistem
  çağrısıdır; çekirdek, cevabı bekleyen tarafa işlemciyi doğrudan devreder (QEMU'da gidiş-dönüş ~30–50 µs).
- **İsim sunucusu (`isimler`):** Servisler kendini bir adla kaydeder, istemciler adla bulur.
  Her program açılışta isim sunucusuna giden bir tutamakla başlar.
- **Kullanıcı alanında sürücü:** Klavye sürücüsü (`klavye`) bir programdır. Çekirdek ona yalnızca
  klavye G/Ç portlarına erişim izni verir ve IRQ 1 kesmesini mesaj olarak iletir.
- **Gözetmen:** Açılış servislerini izler; çöken sürücüyü otomatik olarak yeniden başlatır.
  Sistem çalışmaya devam eder. (Sürücü çöktüğü anda onun içinde bekleyen birkaç tuş kaybolabilir.)
- **Çok çekirdek (SMP):** Tüm işlemci çekirdekleri çalışır. Her çekirdeğin kendi APIC zamanlayıcısı vardır.
- **Önleyici çok görevlilik:** Görevler 10 ms'lik dilimlerle sırayla çalışır ve çekirdekler arasında taşınır.
- **Kullanıcı programları:** Her program kendi adres alanında, halka 3'te (kullanıcı modunda) çalışır. ELF dosyaları yüklenir; programlar `int 0x80` ile sistem çağrısı yapar.
- **Yalıtım:** Hata yapan program kapatılır, sistem çalışmaya devam eder. Çekirdek, kullanıcının verdiği her adresi kullanmadan önce kontrol eder.
- **Temeller:**
  - Kendi sayfa tabloları, fiziksel bellek yöneticisi ve `kmalloc`
  - ACPI (MADT), LAPIC ve IOAPIC
  - Türkçe Q PS/2 klavye (kullanıcı alanında)
  - Türkçe karakter destekli metin konsolu

## Derleme ve çalıştırma

Gerekenler (Ubuntu/Debian):

```sh
sudo apt install build-essential nasm xorriso qemu-system-x86 git ovmf python3-pil mtools dosfstools
```

```sh
make        # çekirdeği, build/pyos.iso kalıbını ve build/disk.img diskini derler
make disk       # sadece disk kalıbını yeniden oluşturur (64 MiB, FAT32)
make run        # QEMU'da 4 çekirdekle, diskle çalıştırır (BIOS); çekirdek mesajları terminalde görünür
make run-uefi   # QEMU'da UEFI ile çalıştırır
make test       # otomatik deneme: disksiz ve diskli açılış, programlar, kabuk, dosya testi
make clean      # derleme çıktılarını siler
```

`disk/` klasöründeki her şey diskin köküne, derlenen programlar `/bin` klasörüne kopyalanır
(`tools/mkdisk.py`). Sistemde yapılan değişiklikler `build/disk.img` dosyasında kalır.
Diski sıfırlamak için `make disk` yazın.

## Kabuk komutları

| Komut (Türkçe adı) | Ne yapar |
|---|---|
| `yardım` | Komut listesi |
| `ls [-l]` (`liste`) | Klasör içeriği; `-l` boyut ve tarihi de gösterir |
| `cd`, `pwd` (`gir`, `nerede`) | Klasör değiştirme, bulunulan klasör |
| `cat` (`göster`) | Dosya içeriğini yazar |
| `echo` (`yaz`) | Metin yazar; `echo merhaba > dosya.txt`, `>>` sona ekler |
| `mkdir [-p]` (`klasör`), `touch` (`oluştur`) | Klasör ve boş dosya oluşturur |
| `rm [-r]` (`sil`), `mv` (`taşı`), `cp` (`kopyala`) | Silme, taşıma/yeniden adlandırma, kopyalama |
| `df` (`disk`), `date` (`tarih`) | Disk doluluğu, tarih ve saat (Türkiye saati) |
| `clear` (`temizle`), `exit` (`çıkış`) | Ekranı temizler; çekirdek kabuğuna döner |
| `<program> [argüman...]` | `/bin/<program>` dosyasını çalıştırır, bitmesini bekler. Çıktısı da `>` ile dosyaya yönlendirilebilir |

Tırnak içindeki boşluklar tek argüman sayılır: `mkdir "yeni klasör"`.
Tab adı tamamlar, ↑/↓ geçmişte gezinir, Ctrl+L ekranı temizler, Ctrl+C satırı iptal eder.

## Çekirdek kabuğu komutları

Disk yoksa ya da kabuktan `çıkış` ile çıkılırsa çekirdeğin kendi deneme kabuğu açılır.

| Komut | Ne yapar |
|---|---|
| `yardım` | Komut listesi |
| `bilgi`, `bellek`, `süre` | Sistem bilgisi, bellek kullanımı, açık kalma süresi |
| `çekirdekler` | İşlemci çekirdekleri, doluluk oranları ve "iş var" uyandırma sayıları |
| `görevler` | Çalışan görevler (hangi çekirdekte, ne durumda) |
| `programlar` | Çalıştırılabilir kullanıcı programları |
| `süreçler` | Çalışan kullanıcı süreçleri |
| `servisler` | Açılış servisleri, yeniden başlatma sayıları, isim sunucusundaki kayıtlar |
| `çalıştır <ad> [ad...]` | Programları aynı anda çalıştırır ve bitmelerini bekler |
| `kabuk` | Kullanıcı kabuğunu açar |
| `pci` | PCI aygıtlarının listesi |
| `test-görev` | Çekirdek sayısının iki katı görevi tüm çekirdeklere dağıtır |
| `test-bellek` | `kmalloc`/`kfree` testi |
| `test-sürücü` | Klavye sürücüsünü bilerek çökertir; gözetmen onu yeniden başlatır |
| `test-bölme`, `test-sayfa` | Çekirdekte bilerek hata oluşturur (hata ekranı) |
| `temizle` (Ctrl+L), `yeniden-başlat` | |

↑ tuşu son komutu geri getirir, Esc satırı siler.

## Kullanıcı programları (`userspace/programs/`)

| Program | Ne gösterir |
|---|---|
| `merhaba` | Sistem çağrıları: yazma, uyuma, süreç ve çekirdek numarası |
| `hesap` | İşlemciyi yoran hesap. Birkaç tane aynı anda çalıştırınca görevlerin çekirdekler arasında paylaşıldığı görülür |
| `hata` | Çekirdek belleğini okumaya çalışır; sadece bu program kapatılır |
| `kotu-cagri` | Çekirdeğe geçersiz adres verir; çekirdek hata koduyla reddeder |
| `ipc-test` | Bir `yanki` sunucusu başlatır, ona 20 000 istek gönderir ve mesajlaşma hızını ölçer |
| `kabuk` | Kullanıcı kabuğu (yukarıda) |
| `say` | Dosyalardaki satır, kelime, harf ve bayt sayısı (Unix'teki `wc` gibi) |
| `disk-bilgi` | Disk modeli, bölüm tablosu ve okuma hızı |
| `dosya-test` | Dosya sistemini 34 adımda dener: Türkçe uzun adlar, büyük dosyalar, taşıma, silme |

## Servisler (`userspace/servers/`)

| Servis | Ne yapar |
|---|---|
| `isimler` | İsim sunucusu: `klavye` gibi adları portlara bağlar |
| `klavye` | PS/2 klavye sürücüsü (Türkçe Q). Kabuk tuşları ondan mesajla alır |
| `ahci` | SATA disk sürücüsü. Çekirdek ona yalnızca kendi PCI aygıtının yazmaçlarını, DMA belleğini ve MSI kesmesini verir. `disk0` adıyla kaydolur |
| `dosya` | FAT32 dosya sistemi sunucusu. `disk0`'ı kullanır, `dosya` adıyla kaydolur |
| `yanki` | Gelen mesajı geri gönderen deneme sunucusu (`ipc-test` kullanır) |

Yeni program eklemek için `userspace/programs/` klasörüne bir `.c` dosyası koymak yeterli.
`make` onu derleyip ISO'ya ve diskin `/bin` klasörüne ekler. Kabukta adını yazınca çalışır.
`main(int argc, char **argv)` argümanları alır. `getenv("PWD")` ile çalışma klasörüne erişilir.

`test-bölme` ve `test-sayfa` çekirdekte bilerek hata oluşturur; çekirdek bunu yakalayıp
hata ekranını gösterir ve diğer tüm çekirdekleri durdurur:

![Hata ekranı](docs/ekran-panik.png)

## Klasör yapısı

| Yol | Ne işe yarar |
|---|---|
| `kernel/src/main.c` | Giriş noktası (`kmain`): tüm parçaları sırayla başlatır |
| `kernel/src/kshell.c` | Çekirdek içi deneme kabuğu (ayrı bir görev olarak çalışır) |
| `kernel/src/arch/gdt.c` | Her çekirdek için GDT ve TSS |
| `kernel/src/arch/idt.c` | Kesme tablosu ve kesmeleri ilgili fonksiyona yönlendirme |
| `kernel/src/arch/interrupts.asm` | 256 kesme girişi: yazmaçları kaydeder, `swapgs`, görev değişimi |
| `kernel/src/arch/smp.c` | Diğer çekirdekleri uyandırma, çekirdek başına veri (GS) |
| `kernel/src/arch/apic.c` | LAPIC (çekirdek zamanlayıcısı, IPI) ve IOAPIC |
| `kernel/src/arch/acpi.c` | ACPI tablolarından kesme denetleyicilerini bulma |
| `kernel/src/arch/pic.c`, `pit.c` | Eski kesme denetleyicisi ve zamanlayıcı (sadece açılışta) |
| `kernel/src/arch/panic.c` | Kurtarılamaz hatalarda hata ekranı |
| `kernel/src/sched/sched.c` | Görev zamanlayıcı: hazır kuyruğu, uyuma, engelleme, doğrudan devir |
| `kernel/src/ipc/port.c` | Mesajlaşma: portlar, tutamaklar, istek/cevap, kesmeleri mesaja çevirme |
| `kernel/src/ipc/kclient.c` | Çekirdek kabuğunun servislere mesaj göndermesi |
| `kernel/src/proc/services.c` | Açılış servisleri ve onları izleyen gözetmen |
| `kernel/src/proc/process.c` | Süreçler: adres alanı, başlatma, hata durumunda kapatma |
| `kernel/src/proc/elf.c` | ELF program yükleyici |
| `kernel/src/proc/syscall.c` | Sistem çağrıları (`int 0x80`) |
| `kernel/src/proc/modules.c` | Bootloader'ın yüklediği program dosyaları |
| `kernel/src/mm/` | Fiziksel bellek (`pmm`), sayfa tabloları (`vmm`), `kmalloc` (`heap`) |
| `kernel/src/arch/pci.c` | PCI aygıtlarını bulma, MSI kesmesi ayarlama |
| `kernel/src/mm/memobj.c` | Süreçler arasında paylaşılan bellek nesneleri (DMA için art arda sayfalar) |
| `kernel/src/drivers/` | Konsol (ANSI renk kodlarıyla), ekran, font, seri port, saat (RTC) |
| `common/` | Çekirdek ve programların ortak kodu: `snprintf`, `memcpy`, UTF-8, sistem çağrısı ve mesaj tanımları |
| `userspace/lib/` | Programların kütüphanesi: başlangıç kodu (`crt0`), `printf`, `malloc`, dosya fonksiyonları (`file.c`), mesajlaşma |
| `userspace/programs/` | Kullanıcı programları |
| `userspace/servers/` | Sürücüler ve servisler (kullanıcı alanında) |
| `disk/` | Diskin içeriği (kalıba kopyalanır) |
| `tools/mkdisk.py` | MBR + FAT32 disk kalıbı oluşturur |
| `tools/qemu_test.py` | QEMU'yu açıp Türkçe metin yazdıran ve ekran görüntüsü alan test aracı |

## Yol haritası

- [x] **Aşama 1:** Limine ile açılış, ekran ve seri port
- [x] **Aşama 2:** GDT, kesmeler (IDT), bellek yönetimi, PS/2 klavye
- [x] **Aşama 3:** APIC, SMP (tüm çekirdekler), çok görevlilik, kullanıcı modu, sistem çağrıları
- [x] **Aşama 4:** Mikroçekirdeğe geçiş: IPC, isim sunucusu, kullanıcı alanında sürücüler
- [x] **Aşama 5:** AHCI disk, FAT32, kabuk
- [ ] **Aşama 6:** Fare, pencere yöneticisi, terminal, dosya yöneticisi, editör, oyun
- [ ] **Aşama 7:** USB, NVMe, ses, ağ (lwIP)

### Bilinen eksikler

- Ctrl+C, çalışan bir programı durdurmaz; sadece yazılan satırı iptal eder.
- Yalnızca ilk SATA diski (`disk0`) kullanılır.
- Görev değişiminde FPU/SSE yazmaçları henüz saklanmıyor. Programlar kayan noktalı sayı kullanmamalı.

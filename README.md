# PyOs ++

x86_64 için, C ile sıfırdan yazılan, mikroçekirdek tabanlı, çok çekirdekli bir masaüstü işletim sistemi.

![Aşama 4: mikroçekirdek, kullanıcı alanında klavye sürücüsü](docs/ekran-asama4.png)

Şu an çalışanlar:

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
sudo apt install build-essential nasm xorriso qemu-system-x86 git ovmf python3-pil
```

```sh
make        # çekirdeği ve build/pyos.iso kalıbını derler (Limine'ı ilk seferde indirir)
make run        # QEMU'da 4 çekirdekle çalıştırır (BIOS); çekirdek mesajları terminalde görünür
make run-uefi   # QEMU'da UEFI ile çalıştırır
make test       # otomatik deneme: açılır, program çalıştırır, sonuçları kontrol eder
make clean      # derleme çıktılarını siler
```

## Çekirdek kabuğu komutları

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

## Servisler (`userspace/servers/`)

| Servis | Ne yapar |
|---|---|
| `isimler` | İsim sunucusu: `klavye` gibi adları portlara bağlar |
| `klavye` | PS/2 klavye sürücüsü (Türkçe Q). Kabuk tuşları ondan mesajla alır |
| `yanki` | Gelen mesajı geri gönderen deneme sunucusu (`ipc-test` kullanır) |

Yeni program eklemek için `userspace/programs/` klasörüne bir `.c` dosyası koymak yeterli.
`make` onu derleyip ISO'ya ekler, `programlar` komutunda görünür.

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
| `kernel/src/drivers/` | Konsol, ekran, font, seri port |
| `common/` | Çekirdek ve programların ortak kodu: `snprintf`, `memcpy`, UTF-8, sistem çağrısı ve mesaj tanımları |
| `userspace/lib/` | Programların başlangıç kodu (`crt0`), küçük kütüphane (`printf`) ve mesajlaşma yardımcıları |
| `userspace/programs/` | Kullanıcı programları |
| `userspace/servers/` | Sürücüler ve servisler (kullanıcı alanında) |
| `tools/qemu_test.py` | QEMU'yu açıp Türkçe metin yazdıran ve ekran görüntüsü alan test aracı |

## Yol haritası

- [x] **Aşama 1:** Limine ile açılış, ekran ve seri port
- [x] **Aşama 2:** GDT, kesmeler (IDT), bellek yönetimi, PS/2 klavye
- [x] **Aşama 3:** APIC, SMP (tüm çekirdekler), çok görevlilik, kullanıcı modu, sistem çağrıları
- [x] **Aşama 4:** Mikroçekirdeğe geçiş: IPC, isim sunucusu, kullanıcı alanında sürücüler
- [ ] **Aşama 5:** AHCI disk, FAT32, kabuk
- [ ] **Aşama 6:** Fare, pencere yöneticisi, terminal, dosya yöneticisi, editör, oyun
- [ ] **Aşama 7:** USB, NVMe, ses, ağ (lwIP)

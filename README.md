# PyOs ++

x86_64 için, C ile sıfırdan yazılan, mikroçekirdek tabanlı, çok çekirdekli bir masaüstü işletim sistemi.

![Aşama 6: masaüstü — dosya yöneticisi, terminal, Yılan oyunu](docs/ekran-asama6.png)

Şu an çalışanlar:

- **Aşama 6 eksiklerinin giderilmesi:**
  - **Ctrl+C programı durdurur:** Terminalde ya da metin konsolunda çalışan program (ve onun başlattığı
    programlar) durdurulur, kabuk `^C` yazıp devam eder. Uyuyan, mesaj bekleyen ya da işlemciyi
    meşgul eden programlarda çalışır. Çekirdek kabuğunda `durdur <numara>` da aynı işi yapar.
  - **Birden çok disk:** `ahci` en fazla 4 SATA diski `disk0`…`disk3` adlarıyla sunar. İlk disk kök
    klasördür (`/`); diğerleri için birer `dosya` sunucusu açılır ve `/disk1`, `/disk2`… klasörlerine
    bağlanır. `df` hepsini gösterir; `mv` diskler arasında kopyalayıp siler.
  - **Kayan noktalı sayılar (FPU/SSE):** Görev değişiminde yazmaçlar (`fxsave`/`fxrstor`) saklanır.
    Programlar `double`, `<math.h>` (`sqrt`, `sin`, `cos`…) ve `printf("%.2f")` kullanabilir.
  - **Pano ve metin seçme:** Not Defteri'nde fareyle ya da Shift+oklarla seçme, çift tıklayınca kelime
    seçme, Ctrl+C/X/V/A. Terminalde fareyle seçilen metin Ctrl+Shift+C ile kopyalanır, Ctrl+Shift+V ya da
    sağ tıkla yapıştırılır. Pano tüm uygulamalarda ortaktır (`gui_clip_set`/`gui_clip_get`).
  - **Ekran çözünürlüğü:** Yeni **Ekran** uygulamasından 800×600 ile 1920×1080 arasında çözünürlük
    seçilir. Pencere sunucusu ekran kartını (QEMU/Bochs/VirtualBox VBE) yeni moda alır, pencereleri
    sığdırır ve seçimi `/ekran.txt` dosyasına kaydeder. Oturum kapanınca konsol açılış çözünürlüğüne döner.

![Ekran Ayarları: çözünürlük 1024×768'e alındı](docs/ekran-cozunurluk.png)

- **Masaüstü (aşama 6):**
  - Disk varsa açılışta kendiliğinden başlar. `pencere` sunucusu ekranı çekirdekten devralır ve
    tüm pencereleri kendisi çizer (gölgeler, başlık çubukları, duvar kâğıdı, görev çubuğu, saat).
  - Pencereler fareyle taşınır, köşesinden boyutlandırılır, büyütülür, simge durumuna küçültülür.
    Masaüstü simgelerine çift tıklanır, Başlat menüsünden program açılır.
  - Programlar pencerelerini paylaşılan bellekte kendileri çizer; sunucu sadece değişen bölgeleri
    ekrana kopyalar.
  - Kısayollar: Ctrl+Alt+T terminal, Ctrl+Alt+D dosyalar, Ctrl+Alt+N Not Defteri, Ctrl+Alt+Y Yılan,
    Alt+Tab pencereler arasında geçiş, Alt+F4 pencereyi kapatır.
  - Başlat menüsündeki **Oturumu kapat**, tüm programları kapatıp metin konsoluna döner.
- **Fare:** PS/2 fare (tekerlek dahil) `klavye` sürücüsünde çalışır.
- **Uygulamalar:**
  - `terminal`: renkli, Türkçe karakterli, 500 satır geçmişli terminal. İçinde `kabuk` çalışır.
    Shift+PgUp/PgDn ya da tekerlekle geriye kaydırılır.
  - `dosyalar`: dosya yöneticisi. Klasörlerde gezinme, yeni klasör, yeniden adlandırma, silme.
    Programlara çift tıklayınca çalışır, metin dosyaları Not Defteri'nde açılır.
  - `editor` (Not Defteri): satır numaralı metin düzenleyici, Ctrl+S ile kaydetme.
  - `yilan`: Yılan oyunu. En yüksek puan diske kaydedilir.
  - `ekran`: Ekran Ayarları, çözünürlük seçimi.
- **Zamanlayıcılar:** Programlar çekirdekten "her N ms'de bir mesaj gönder" isteyebilir
  (imleç yanıp sönmesi, oyun, saat bunu kullanır).
- **Disk ve dosyalar:**
  - PCI veri yolu taranır.
  - `ahci` SATA disk sürücüsü kullanıcı alanında çalışır. Diske DMA ile, MSI kesmeleriyle erişir
    (QEMU'da ~300 MiB/s okuma).
  - `dosya` sunucusu FAT32 okur ve yazar: uzun ve Türkçe dosya adları, klasörler, yeniden adlandırma.
  - Programlar POSIX'e benzer `open/read/write/lseek/stat/mkdir/opendir...` fonksiyonlarını kullanır.
- **Kabuk (`kabuk`):**
  - Masaüstündeki terminalde çalışır; oturum kapatılınca metin konsolunda da açılır.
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
make test       # otomatik deneme: disksiz açılış; diskle masaüstü, terminalde komutlar, oturumu kapatma;
                # Ctrl+C, pano, ikinci disk ve çözünürlük değiştirme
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
| `df` (`disk`), `date` (`tarih`) | Tüm disklerin doluluğu, tarih ve saat (Türkiye saati) |
| `clear` (`temizle`), `exit` (`çıkış`) | Ekranı temizler; kabuktan çıkar (terminalde pencereyi kapatır) |
| `<program> [argüman...]` | `/bin/<program>` dosyasını çalıştırır, bitmesini bekler. Çıktısı da `>` ile dosyaya yönlendirilebilir |

Tırnak içindeki boşluklar tek argüman sayılır: `mkdir "yeni klasör"`.
Tab adı tamamlar, ↑/↓ geçmişte gezinir, Ctrl+L ekranı temizler. Ctrl+C yazılan satırı iptal eder;
bir program çalışıyorsa onu durdurur.

## Çekirdek kabuğu komutları

Disk yoksa, ya da masaüstü oturumu kapatılıp metin kabuğundan da `çıkış` ile çıkılırsa çekirdeğin
kendi deneme kabuğu açılır.

| Komut | Ne yapar |
|---|---|
| `yardım` | Komut listesi |
| `bilgi`, `bellek`, `süre` | Sistem bilgisi, bellek kullanımı, açık kalma süresi |
| `çekirdekler` | İşlemci çekirdekleri, doluluk oranları ve "iş var" uyandırma sayıları |
| `görevler` | Çalışan görevler (hangi çekirdekte, ne durumda) |
| `programlar` | Çalıştırılabilir kullanıcı programları |
| `süreçler` | Çalışan kullanıcı süreçleri |
| `durdur <numara>` | Bir süreci (ve başlattığı süreçleri) durdurur |
| `servisler` | Açılış servisleri, yeniden başlatma sayıları, isim sunucusundaki kayıtlar |
| `çalıştır <ad> [ad...]` | Programları aynı anda çalıştırır ve bitmelerini bekler |
| `masaüstü` | Masaüstünü (pencere sunucusunu) açar |
| `kabuk` | Kullanıcı kabuğunu metin konsolunda açar |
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
| `disk-bilgi [numara]` | Disk modeli, bölüm tablosu ve okuma hızı (`disk-bilgi 1`: ikinci disk) |
| `dosya-test` | Dosya sistemini 34 adımda dener: Türkçe uzun adlar, büyük dosyalar, taşıma, silme |
| `terminal` | Masaüstü terminali. `terminal /bin/program argüman` tek bir programı pencerede çalıştırır |
| `dosyalar` | Dosya yöneticisi (Backspace üst klasör, F2 ad değiştir, Delete sil, Ctrl+N yeni klasör) |
| `editor` | Not Defteri: `editor dosya.txt`. Ctrl+S kaydet, Ctrl+Q çık, Ctrl+C/X/V/A pano |
| `yilan` | Yılan oyunu: oklar ya da W A S D, Boşluk başla, P duraklat |
| `ekran` | Ekran Ayarları: çözünürlük seçimi (oklar ve Enter ya da fare) |
| `bekle [-y] <saniye>` | Bekler (`-y`: işlemciyi meşgul ederek). Ctrl+C denemesi için |
| `fpu-test` | Kayan noktalı sayı yazmaçlarının görev değişiminde korunduğunu dener |

## Servisler (`userspace/servers/`)

| Servis | Ne yapar |
|---|---|
| `isimler` | İsim sunucusu: `klavye` gibi adları portlara bağlar |
| `klavye` | PS/2 klavye (Türkçe Q) ve fare sürücüsü. Olayları abone olan programa (masaüstünde `pencere`) mesajla gönderir |
| `pencere` | Pencere sunucusu: ekranı devralır, pencereleri birleştirir, fare ve klavyeyi odaktaki pencereye iletir, görev çubuğu ve Başlat menüsü, pano, çözünürlük değiştirme |
| `ahci` | SATA disk sürücüsü. Çekirdek ona yalnızca kendi PCI aygıtının yazmaçlarını, DMA belleğini ve MSI kesmesini verir. Bulduğu diskleri `disk0`…`disk3` adlarıyla kaydeder |
| `dosya` | FAT32 dosya sistemi sunucusu. `disk0` için `dosya`, diğer diskler için `dosya1`… adıyla kaydolur (`/disk1`…) |
| `yanki` | Gelen mesajı geri gönderen deneme sunucusu (`ipc-test` kullanır) |

Masaüstü programı yazmak için `#include <gui.h>`:

```c
struct gui_window *w = gui_open("Merhaba", 400, 300, GUI_RESIZABLE);
gfx_fill(&w->c, 0, 0, w->w, w->h, TH_BG);
gfx_text(&w->c, 20, 20, "Merhaba dünya", TH_TEXT);
gui_flush(w);
for (;;) { struct gui_event ev; gui_wait(&ev); if (ev.type == GUI_EV_CLOSE) return 0; }
```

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
| `kernel/src/drivers/` | Konsol (ANSI renk kodlarıyla), ekran, seri port, saat (RTC) |
| `common/` | Çekirdek ve programların ortak kodu: `snprintf`, `memcpy`, UTF-8, font, sistem çağrısı ve mesaj tanımları (`pyos/gui.h`, `pyos/console.h`...) |
| `userspace/lib/` | Programların kütüphanesi: başlangıç kodu (`crt0`), `printf`, `malloc`, dosya fonksiyonları (`file.c`), program başlatma (`exec.c`), mesajlaşma, çizim (`gfx.c`) ve pencere (`gui.c`) kütüphaneleri |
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
- [x] **Aşama 6:** Fare, pencere yöneticisi, terminal, dosya yöneticisi, editör, oyun
  - [x] Eksikler: Ctrl+C ile durdurma, birden çok disk, FPU/SSE, pano ve seçme, çözünürlük değiştirme
- [ ] **Aşama 7:** USB, NVMe, ses, ağ (lwIP)

### Bilinen eksikler

- Çözünürlük sadece QEMU/Bochs/VirtualBox'ın VBE uyumlu ekran kartlarında değiştirilebilir; diğer
  kartlarda açılış çözünürlüğü kullanılır (Ekran uygulaması bunu söyler).
- Diskler açılışta bulunur; sonradan takılan disk görülmez. Disk başına sadece ilk FAT32 bölümü kullanılır.
- Ctrl+C, programın açtığı dosyaları kaydetmeden kapatır (Unix'teki gibi programa haber verilmez).

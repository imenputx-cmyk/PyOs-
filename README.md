# PyOs ++

x86_64 için, C ile sıfırdan yazılan, mikroçekirdek tabanlı, çok çekirdekli bir masaüstü işletim sistemi.

![Aşama 7: ağ bilgisi, ping, NVMe ve USB bellek, ses çalma](docs/ekran-asama7.png)

Şu an çalışanlar:

![Aşama 7 eksikleri: Realtek ağ kartı, HTTPS ile indirme (ve güvenilmeyen sertifikanın reddi), aynı anda iki ses](docs/ekran-asama7-eksikler.png)

- **Aşama 7 eksiklerinin giderilmesi:**
  - **USB bellek her an takılabilir:** Ne zaman takılırsa takılsın `/diskN` klasörüne bağlanır, başka bir
    bellek takılınca o da bağlanır. **Güvenle çıkarma:** `çıkar /disk1` (ya da `eject`) her şeyi diske
    yazar ve bağlantıyı keser; "güvenle çıkarılabilir" yazınca bellek çekilir. Çıkarılmadan çekilirse de
    sistem bunu fark edip klasörü kaldırır.
  - **USB hub (çoklayıcı):** Hub'a ve hub'a takılı hub'a bağlı aygıtlar (klavye, fare, bellek) çalışır;
    hub'a sonradan takılan aygıtlar da görülür. USB 2 hub arkasındaki yavaş aygıtlar için "işlem
    çevirici" (TT) ayarlanır.
  - **Ses karıştırıcı:** Aynı anda 4 program ses çalabilir; sürücü sesleri toplar. Her ses kartın hızına
    (48 kHz) çevrilir (yeniden örnekleme), bu yüzden 4000–192000 Hz arası her WAV çalınır.
    Kabukta `komut &` programı beklemeden arka planda çalıştırır: `cal müzik.wav &`.
  - **Realtek RTL8139 ağ kartı** (`rtl8139`): QEMU'da `make run-ag NIC=rtl8139`. Bu kartın MSI kesmesi
    yok; sürücü kartı yoklar (trafik varken 1 ms, boşta 10 ms). Kartlar üreticiye göre ayrılır
    (Intel → `e1000`, Realtek → `rtl8139`).
  - **HTTPS:** `indir https://...` şifreli bağlantıyla indirir (**BearSSL 0.6**, `third_party/bearssl`).
    Sunucunun sertifikası güvenilen bir köke bağlanmalı, süresi geçerli olmalı ve adrese ait olmalı;
    değilse indir bağlantıyı keser ve nedenini söyler. Güvenilen kökler `/sistem/sertifikalar.pem`
    dosyasındadır (derleyen bilgisayarın kök sertifikaları diske kopyalanır), `indir -ca kök.pem`
    başka bir dosya verir. IP adresiyle de bağlanılır (`https://10.0.2.2/`): o zaman IP adresi
    sertifikada yazmalıdır (BearSSL bunu denetlemediği için indir kendisi denetler). Şifreleme anahtarları için çekirdekte bir **rastgelelik havuzu** var:
    her kesmenin geliş anı ve varsa işlemcinin donanım üreteci (RDRAND/RDSEED) karıştırılır.
  - **IPv6:** Kart yerel adresini (`fe80::`) kendisi kurar, genel adresini yönlendiricinin duyurusundan
    alır (SLAAC). `ping fec0::2`, `ping -6 ad`, `indir http://[fec0::2]:8080/`; `web-sunucu` IPv6
    istemcilere de cevap verir; `ag-bilgi` adresleri gösterir. DHCPv6 yok.
  - **Mikrofon / hat girişi:** `kaydet ses.wav 5` beş saniye kaydeder (`-h 16000` hızı değiştirir),
    `cal ses.wav` ile dinlenir. Aynı anda tek program kayıt yapabilir; çalmayla birlikte çalışır.
  - **4 KiB sektörlü USB diskler** de okunup yazılır.
  - **`/sistem/hosts`:** Bir ada elle IP vermek için (Unix'teki `/etc/hosts` gibi):
    `echo 10.0.2.2 deneme.pyos > /sistem/hosts`.
  - **Kayıp kesmeye dayanıklı disk sürücüleri:** NVMe sürücüsü bazen açılışta takılıyordu: denetleyici
    işi bitirdiği hâlde ilk kesme gelmiyordu. `nvme` ve `ahci` artık beklerken 50 ms'de bir de bakar.

- **Aşama 7 — donanım:** Hepsi kullanıcı alanında çalışan ayrı sürücülerdir; aygıt yoksa sessizce kapanırlar.
  - **NVMe disk** (`nvme`): yönetim ve G/Ç kuyrukları, MSI-X kesmesi, büyük aktarımlar (PRP listesi).
    Her ad alanı bir disktir. Diskler sırayla numara alır: önce SATA, sonra NVMe, sonra USB.
    Sadece NVMe diskle de açılır (QEMU'da ~300 MiB/s).
  - **USB** (`usb`, xHCI denetleyicisi — USB 1/2/3):
    - **Klavye:** tuşlar PS/2 tarama kodlarına çevrilip `klavye` sürücüsüne gönderilir; Türkçe Q, AltGr ve
      Ctrl+C aynı yoldan geçer. Basılı tutulan tuş tekrarlanır.
    - **Fare ve tablet:** HID rapor tanımı çözümlenir (düğmeler, X/Y, tekerlek). Tablet mutlak konum verir:
      QEMU'da fare pencereye hapsolmaz.
    - **USB bellek** (Bulk-Only + SCSI): `diskN` olarak kaydolur ve `/diskN` klasörüne bağlanır.
    - Çalışırken takıp çıkarma. PS/2 denetleyicisi olmayan bilgisayarlarda klavye ve fare sadece USB'den gelir.
  - **Ağ** (`e1000` + `ag`): Intel e1000/e1000e ağ kartı sürücüsü, TCP/IP için **lwIP 2.2.0**
    (`third_party/lwip`). DHCP ile adres alır, DNS ile ad çözer. Programlar `<pyos.h>`'deki `net_*`
    fonksiyonlarıyla TCP ve UDP soketi açar (`net_connect`, `net_listen`, `net_accept`, `net_send`…).
    Programlar: `ping`, `indir` (HTTP/HTTPS ile dosya indirme, ~7 MB/s), `web-sunucu`, `ag-bilgi`.
  - **Ses** (`ses`, Intel HD Audio): kodek taranır, her çıkış ucundan (hoparlör, kulaklık, hat çıkışı)
    DAC'a giden yol bulunup açılır. `cal müzik.wav` WAV dosyası çalar (8/16 bit, mono/stereo,
    8–96 kHz), `cal -ton 440` deneme sesi, `cal -ses 50` ses düzeyi. Diskte örnek: `/müzik/neşeye-övgü.wav`.
  - Çekirdek: MSI-X kesmeleri (NVMe ve bazı USB denetleyicileri bunu ister).

![Aşama 6: masaüstü — dosya yöneticisi, terminal, Yılan oyunu](docs/ekran-asama6.png)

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
make run        # QEMU'da 4 çekirdekle, diskle çalıştırır (BIOS); çekirdek mesajları terminalde görünür.
                # USB tablet, ses kartı ve ağ kartı da takılıdır
make run USB=bellek.img NVME=nvme.img   # ek olarak USB bellek ve/veya NVMe disk takar
make run-ag     # ağ ile; bilgisayardaki http://localhost:8080 PyOs'taki web-sunucu'ya gider
make run-uefi   # QEMU'da UEFI ile çalıştırır
make test       # otomatik deneme: disksiz açılış; diskle masaüstü, terminalde komutlar, oturumu kapatma;
                # Ctrl+C, pano, ikinci disk, çözünürlük; Aşama 7: PS/2'siz (USB klavye/fare),
                # NVMe + USB bellek, ağ testi, ses kaydında 440 Hz denetimi; RTL8139, HTTPS,
                # IPv6, mikrofon; USB hub, 4 KiB sektörlü disk, takıp çıkarma
make clean      # derleme çıktılarını siler
```

`disk/` klasöründeki her şey diskin köküne, derlenen programlar `/bin` klasörüne kopyalanır
(`tools/mkdisk.py`). Sistemde yapılan değişiklikler `build/disk.img` dosyasında kalır.
Diski sıfırlamak için `make disk` yazın.

Başka bir disk kalıbı yapmak için (örneğin USB bellek): `LABEL=BELLEK python3 tools/mkdisk.py bellek.img 64 klasör/`.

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
| `eject <klasör>` (`çıkar`) | Diski güvenle çıkarır: `çıkar /disk1` |
| `clear` (`temizle`), `exit` (`çıkış`) | Ekranı temizler; kabuktan çıkar (terminalde pencereyi kapatır) |
| `<program> [argüman...]` | `/bin/<program>` dosyasını çalıştırır, bitmesini bekler. Çıktısı da `>` ile dosyaya yönlendirilebilir |
| `<program> ... &` | Programı arka planda çalıştırır, beklemez (Ctrl+C onu durdurmaz) |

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
| `ag-bilgi` | Ağ kartı, MAC, IP adresi, ağ geçidi, DNS, paket sayıları. `ag-bilgi dns 1.1.1.1` DNS sunucusunu değiştirir |
| `ping [-c sayı] [-4\|-6] <adres>` | ICMP yankı isteği gönderir (IPv4 ya da IPv6), gidiş-dönüş süresini ölçer |
| `indir [-ca kök.pem] <http(s)://...> [dosya]` | HTTP ya da HTTPS ile dosya indirir (`-`: ekrana yazar). Yönlendirmeleri izler; sertifikayı denetler |
| `web-sunucu [port] [klasör]` | Klasördeki dosyaları HTTP ile sunar, klasörleri listeler |
| `ag-test` | TCP/UDP soketlerini dener (`tools/yanki_sunucu.py` ile birlikte) |
| `cal <dosya.wav>` | WAV çalar. `cal -ton <Hz> [ms]` sinüs sesi, `cal -ses [0-100]` ses düzeyi. Ctrl+C susturur. Birkaçı aynı anda çalabilir (`&`) |
| `kaydet [-h hız] <dosya.wav> [saniye]` | Mikrofondan / hat girişinden WAV dosyasına kayıt (varsayılan 5 saniye, 48000 Hz, 1 kanal) |

## Servisler (`userspace/servers/`)

| Servis | Ne yapar |
|---|---|
| `isimler` | İsim sunucusu: `klavye` gibi adları portlara bağlar |
| `klavye` | PS/2 klavye (Türkçe Q) ve fare sürücüsü. USB klavye ve fareden gelen girdiyi de dağıtır. Olayları abone olan programa (masaüstünde `pencere`) mesajla gönderir |
| `pencere` | Pencere sunucusu: ekranı devralır, pencereleri birleştirir, fare ve klavyeyi odaktaki pencereye iletir, görev çubuğu ve Başlat menüsü, pano, çözünürlük değiştirme |
| `ahci` | SATA disk sürücüsü. Çekirdek ona yalnızca kendi PCI aygıtının yazmaçlarını, DMA belleğini ve MSI kesmesini verir. Bulduğu diskleri `disk0`…`disk3` adlarıyla kaydeder |
| `nvme` | NVMe disk sürücüsü. Ad alanlarını SATA disklerinden sonraki `diskN` adlarıyla kaydeder |
| `usb` | xHCI USB sürücüsü: klavye, fare, tablet ve USB bellek (`diskN`). Takıp çıkarmayı izler |
| `e1000` | Intel e1000/e1000e ağ kartı sürücüsü (`ag-karti`): ham Ethernet çerçeveleri, paylaşılan bellekte 64 yuva |
| `rtl8139` | Realtek RTL8139 ağ kartı sürücüsü (`ag-karti`, aynı protokol). Kesme yerine yoklama |
| `ag` | Ağ sunucusu: lwIP ile TCP/IP, DHCP, DNS, ping. Programlara soket arayüzü sunar (`pyos/net.h`) |
| `ses` | Intel HD Audio ses sürücüsü: kodek tarama, çıkış yolları, 4 programa kadar karıştırma, 48 kHz'e yeniden örnekleme, mikrofon / hat girişi kaydı (`pyos/sound.h`) |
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
| `userspace/lwip/` | lwIP'nin PyOs ayarları (`lwipopts.h`) ve derleyici uyarlaması (`arch/cc.h`) |
| `third_party/lwip/` | lwIP 2.2.0 kaynak kodu (BSD lisansı, `COPYING`; IPv4 ve IPv6), değiştirilmeden |
| `third_party/bearssl/` | BearSSL 0.6 kaynak kodu (MIT lisansı, `LICENSE.txt`), değiştirilmeden: TLS (HTTPS) |
| `kernel/src/lib/random.c` | Rastgelelik havuzu: kesme zamanları + RDRAND/RDSEED (`SYS_ENTROPY`) |
| `disk/` | Diskin içeriği (kalıba kopyalanır) |
| `tools/mkdisk.py` | MBR + FAT32 disk kalıbı oluşturur |
| `tools/qemu_test.py` | QEMU'yu açıp Türkçe metin yazdıran ve ekran görüntüsü alan test aracı (`{monitör:...}` ile aygıt takıp çıkarır) |
| `tools/yanki_sunucu.py` | Ağ testi için bilgisayarda çalışan TCP/UDP yankı sunucusu |
| `tools/ornek_ses.py`, `tools/wav_frekans.py` | Örnek WAV dosyasını üretir; testte kaydedilen sesin frekansını ölçer (`-birlikte`: karışık seslerde her frekansı arar) |
| `tools/ton_wav.py` | İstenen frekans, hız ve bit sayısında WAV üretir (yeniden örnekleme testi) |
| `tools/https_sunucu.py` | HTTPS testi için bilgisayarda çalışan yerel HTTPS sunucusu |
| `tools/disk4k.py` | 4 KiB sektörlü USB disk testi için kalıp oluşturur |

## Yol haritası

- [x] **Aşama 1:** Limine ile açılış, ekran ve seri port
- [x] **Aşama 2:** GDT, kesmeler (IDT), bellek yönetimi, PS/2 klavye
- [x] **Aşama 3:** APIC, SMP (tüm çekirdekler), çok görevlilik, kullanıcı modu, sistem çağrıları
- [x] **Aşama 4:** Mikroçekirdeğe geçiş: IPC, isim sunucusu, kullanıcı alanında sürücüler
- [x] **Aşama 5:** AHCI disk, FAT32, kabuk
- [x] **Aşama 6:** Fare, pencere yöneticisi, terminal, dosya yöneticisi, editör, oyun
  - [x] Eksikler: Ctrl+C ile durdurma, birden çok disk, FPU/SSE, pano ve seçme, çözünürlük değiştirme
- [x] **Aşama 7:** USB, NVMe, ses, ağ (lwIP)
  - [x] Eksikler: USB bellek her an takma ve güvenle çıkarma, USB hub, ses karıştırıcı ve yeniden
    örnekleme, Realtek RTL8139, HTTPS

### Bilinen eksikler

- Çözünürlük sadece QEMU/Bochs/VirtualBox'ın VBE uyumlu ekran kartlarında değiştirilebilir; diğer
  kartlarda açılış çözünürlüğü kullanılır (Ekran uygulaması bunu söyler).
- SATA ve NVMe diskler açılışta bulunur (sonradan takılamaz). Disk başına sadece ilk FAT32 bölümü kullanılır.
  En fazla 3 ek disk klasörü (`/disk1`…`/disk3`) vardır.
- USB: USB ses/ağ/yazıcı aygıtları desteklenmez. USB 2 hub arkasındaki yavaş aygıtların ayarı QEMU'da denenemedi (QEMU'nun
  USB 2 hub'ı yok).
- Ağ: Intel e1000 ailesi ve Realtek RTL8139. Yaygın Realtek gigabit kartları (RTL8111/8168, `r8169`)
  ve kablosuz kartlar yok (QEMU bunları taklit etmediği için denenemezdi); aynı anda tek ağ kartı kullanılır.
  IPv6'da DHCPv6 yok, adres sadece SLAAC ile alınır; IPv6 QEMU'nun sanal ağında denendi.
- HTTPS: sadece `indir` kullanır (`web-sunucu` şifresiz). Sertifika iptal listeleri denetlenmez. Saat (RTC) yanlışsa sertifikalar
  "süresi dolmuş" görünür.
- Ses: aynı anda en fazla 4 program çalar, 1 program kaydeder; kayıt tek kanallı. Gerçek donanımda
  mikrofon denenmedi. Yeniden örnekleme basit (doğrusal
  aradeğerleme); 48 kHz'den yüksek hızlar biraz kalite kaybeder. 4 yüksek ses birlikte kırpılabilir.
- Ctrl+C, programın açtığı dosyaları kaydetmeden kapatır (Unix'teki gibi programa haber verilmez).

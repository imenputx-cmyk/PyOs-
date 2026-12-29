# PyOs ++ derleme dosyasi
#   make        -> cekirdegi ve ISO kalibini derler
#   make run    -> QEMU'da calistirir
#   make clean  -> derleme ciktilarini siler

CC      := gcc
LD      := ld
AS      := nasm
BUILD   := build
ISO     := $(BUILD)/pyos.iso
KERNEL  := $(BUILD)/kernel.elf
DISK    := $(BUILD)/disk.img
DISK_SIZE := 64

# Cekirdek icin derleyici ayarlari: isletim sistemi olmayan ("freestanding")
# bir ortam icin derliyoruz; standart kutuphane, kayan nokta ve SSE yok.
CFLAGS  := -std=gnu11 -O2 -g -Wall -Wextra \
           -ffreestanding -fno-stack-protector -fno-stack-check \
           -fno-pic -fno-pie -fno-lto -m64 -march=x86-64 \
           -mno-80387 -mno-mmx -mno-sse -mno-sse2 -mno-red-zone \
           -mcmodel=kernel -MMD -MP -Ikernel/include -Icommon/include -Ilimine
LDFLAGS := -nostdlib -static -z max-page-size=0x1000 -T kernel/linker.ld

C_SRCS   := $(shell find kernel/src -name '*.c')
COMMON_SRCS := $(shell find common/src -name '*.c')
ASM_SRCS := $(shell find kernel/src -name '*.asm')
OBJS     := $(patsubst kernel/src/%.c,$(BUILD)/obj/%.o,$(C_SRCS)) \
            $(patsubst kernel/src/%.asm,$(BUILD)/obj/%.asm.o,$(ASM_SRCS)) \
            $(patsubst common/src/%.c,$(BUILD)/obj/common/%.o,$(COMMON_SRCS))

.PHONY: run-ag all disk run run-uefi test clean

all: $(ISO) $(DISK)

$(BUILD)/obj/%.o: kernel/src/%.c limine/limine
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/obj/common/%.o: common/src/%.c limine/limine
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/obj/%.asm.o: kernel/src/%.asm
	@mkdir -p $(dir $@)
	$(AS) -f elf64 $< -o $@

-include $(OBJS:.o=.d)

$(KERNEL): $(OBJS) kernel/linker.ld
	$(LD) $(LDFLAGS) $(OBJS) -o $@

# ---- Kullanici programlari (userspace/programs/*.c -> build/bin/<ad>) ----
# Programlar SSE ve kayan noktali sayi kullanabilir: cekirdek gorev degisiminde bu yazmaclari saklar.
USER_CFLAGS  := -std=gnu11 -O2 -g -Wall -Wextra -ffreestanding -fno-stack-protector \
                -fno-pic -fno-pie -m64 -march=x86-64 -fno-math-errno \
                -MMD -MP -Iuserspace/include -Icommon/include
USER_LDFLAGS := -nostdlib -static -z max-page-size=0x1000 -T userspace/user.ld
USER_LIB_OBJS := $(BUILD)/user/lib/crt0.o \
                 $(patsubst userspace/lib/%.c,$(BUILD)/user/lib/%.o,$(wildcard userspace/lib/*.c)) \
                 $(patsubst common/src/%.c,$(BUILD)/user/common/%.o,$(COMMON_SRCS))
# programs/: kullanici programlari, servers/: servisler ve suruculer (hepsi ayni sekilde derlenir)
USER_PROGRAMS := $(patsubst userspace/programs/%.c,$(BUILD)/bin/%,$(wildcard userspace/programs/*.c))
PROGRAMS     := $(USER_PROGRAMS) \
                $(patsubst userspace/servers/%.c,$(BUILD)/bin/%,$(wildcard userspace/servers/*.c))

$(BUILD)/user/lib/crt0.o: userspace/lib/crt0.asm
	@mkdir -p $(dir $@)
	$(AS) -f elf64 $< -o $@

$(BUILD)/user/lib/%.o: userspace/lib/%.c
	@mkdir -p $(dir $@)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(BUILD)/user/common/%.o: common/src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(BUILD)/user/programs/%.o: userspace/programs/%.c
	@mkdir -p $(dir $@)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(BUILD)/user/programs/%.o: userspace/servers/%.c
	@mkdir -p $(dir $@)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(BUILD)/bin/%: $(BUILD)/user/programs/%.o $(USER_LIB_OBJS) userspace/user.ld
	@mkdir -p $(dir $@)
	$(LD) $(USER_LDFLAGS) $< $(USER_LIB_OBJS) -o $@

# Ag sunucusu "ag": TCP/IP icin lwIP kutuphanesi (third_party/lwip, BSD lisansli)
LWIP_SRCS   := $(wildcard third_party/lwip/src/core/*.c third_party/lwip/src/core/ipv4/*.c third_party/lwip/src/core/ipv6/*.c) \
               third_party/lwip/src/netif/ethernet.c
LWIP_OBJS   := $(patsubst third_party/lwip/src/%.c,$(BUILD)/lwip/%.o,$(LWIP_SRCS))
LWIP_INC    := -Iuserspace/lwip -Ithird_party/lwip/src/include

$(BUILD)/lwip/%.o: third_party/lwip/src/%.c userspace/lwip/lwipopts.h userspace/lwip/arch/cc.h
	@mkdir -p $(dir $@)
	$(CC) $(USER_CFLAGS) $(LWIP_INC) -Wno-unused-parameter -Wno-sign-compare -Wno-address -c $< -o $@

$(BUILD)/user/programs/ag.o: USER_CFLAGS += $(LWIP_INC)

$(BUILD)/bin/ag: $(BUILD)/user/programs/ag.o $(LWIP_OBJS) $(USER_LIB_OBJS) userspace/user.ld
	@mkdir -p $(dir $@)
	$(LD) $(USER_LDFLAGS) $< $(LWIP_OBJS) $(USER_LIB_OBJS) -o $@

# HTTPS (indir): TLS icin BearSSL kutuphanesi (third_party/bearssl, MIT lisansli).
# Isletim sistemine bagli kisimlari kapali: rastgelelik SYS_ENTROPY'den, saat SYS_TIME'dan.
BEARSSL_SRCS   := $(shell find third_party/bearssl/src -name '*.c')
BEARSSL_OBJS   := $(patsubst third_party/bearssl/src/%.c,$(BUILD)/bearssl/%.o,$(BEARSSL_SRCS))
BEARSSL_INC    := -Ithird_party/bearssl/inc
BEARSSL_LIB    := $(BUILD)/bearssl/libbearssl.a

$(BUILD)/bearssl/%.o: third_party/bearssl/src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(USER_CFLAGS) $(BEARSSL_INC) -Ithird_party/bearssl/src -DBR_USE_URANDOM=0 -DBR_USE_UNIX_TIME=0 \
	    -Wno-unused-parameter -Wno-sign-compare -c $< -o $@

$(BEARSSL_LIB): $(BEARSSL_OBJS)
	rm -f $@
	ar rcs $@ $^

$(BUILD)/user/programs/indir.o: USER_CFLAGS += $(BEARSSL_INC)

$(BUILD)/bin/indir: $(BUILD)/user/programs/indir.o $(BEARSSL_LIB) $(USER_LIB_OBJS) userspace/user.ld
	@mkdir -p $(dir $@)
	$(LD) $(USER_LDFLAGS) $< $(USER_LIB_OBJS) $(BEARSSL_LIB) -o $@

-include $(wildcard $(BUILD)/user/*/*.d)
-include $(shell find $(BUILD)/bearssl -name '*.d' 2>/dev/null)

# Limine bootloader'i ilk derlemede otomatik indirilir
limine/limine:
	git clone --depth=1 --branch=v8.x-binary https://github.com/limine-bootloader/limine.git limine
	$(MAKE) -C limine

$(ISO): $(KERNEL) $(PROGRAMS) limine.conf limine/limine
	rm -rf $(BUILD)/iso
	mkdir -p $(BUILD)/iso/boot/limine $(BUILD)/iso/boot/bin $(BUILD)/iso/EFI/BOOT
	cp $(KERNEL) $(BUILD)/iso/boot/kernel.elf
	cp $(PROGRAMS) $(BUILD)/iso/boot/bin/
	# Her program Limine'a "modul" olarak eklenir; cekirdek onlari bellekte bulur.
	cp limine.conf $(BUILD)/iso/boot/limine/limine.conf
	for p in $(notdir $(PROGRAMS)); do \
	    printf '    module_path: boot():/boot/bin/%s\n' $$p >> $(BUILD)/iso/boot/limine/limine.conf; done
	cp limine/limine-bios.sys limine/limine-bios-cd.bin \
	   limine/limine-uefi-cd.bin $(BUILD)/iso/boot/limine/
	cp limine/BOOTX64.EFI $(BUILD)/iso/EFI/BOOT/
	xorriso -as mkisofs -R -r -J -b boot/limine/limine-bios-cd.bin \
	    -no-emul-boot -boot-load-size 4 -boot-info-table -hfsplus \
	    -apm-block-size 2048 --efi-boot boot/limine/limine-uefi-cd.bin \
	    -efi-boot-part --efi-boot-image --protective-msdos-label \
	    $(BUILD)/iso -o $@ 2>/dev/null
	./limine/limine bios-install $@ 2>/dev/null

# ---- Disk: FAT32 kalibi. Programlar /bin'e, disk/ klasorundekiler koke ----
QEMU_DISK  = -boot d -drive file=$(DISK),format=raw,if=none,id=disk0 -device ide-hd,drive=disk0,bus=ide.0
# Asama 7 aygitlari: USB denetleyicisi + tablet (fare QEMU penceresine hapsolmaz), ses karti.
# Ag karti (e1000e) q35'te kendiliginden vardir. Istege bagli: make run USB=bellek.img NVME=nvme.img
QEMU_DEV   = -device qemu-xhci,id=xhci -device usb-tablet,bus=xhci.0 -device ich9-intel-hda -device hda-output \
             $(if $(USB),-drive file=$(USB),format=raw,if=none,id=usbdisk -device usb-storage,drive=usbdisk,bus=xhci.0) \
             $(if $(NVME),-drive file=$(NVME),format=raw,if=none,id=nvm0 -device nvme,serial=PYOS0,drive=nvm0)

# Ornek ses dosyasi derlemede uretilir (depoya ikili dosya koymamak icin)
SAMPLE_WAV := $(BUILD)/ornek.wav
$(SAMPLE_WAV): tools/ornek_ses.py
	@mkdir -p $(BUILD)
	python3 tools/ornek_ses.py $@

# HTTPS icin guvenilen kok sertifikalar: derleyen bilgisayarinkiler kopyalanir (depoda tutulmaz)
CA_BUNDLE ?= $(firstword $(wildcard /etc/ssl/certs/ca-certificates.crt /etc/pki/tls/certs/ca-bundle.crt /etc/ssl/cert.pem))

$(DISK): $(USER_PROGRAMS) $(shell find disk -type f) tools/mkdisk.py $(SAMPLE_WAV)
	python3 tools/mkdisk.py $@ $(DISK_SIZE) disk $(USER_PROGRAMS) "/müzik/neşeye-övgü.wav=$(SAMPLE_WAV)" \
	    $(if $(CA_BUNDLE),"/sistem/sertifikalar.pem=$(CA_BUNDLE)")

disk: $(DISK)

run: $(ISO) $(DISK)
	qemu-system-x86_64 -M q35 -m 256M -smp 4 -cdrom $(ISO) -serial stdio $(QEMU_DISK) $(QEMU_DEV)

# Ag ile: bilgisayardaki localhost:8080, PyOs'taki 80. porta yonlenir (web-sunucu icin)
# Realtek kartla denemek icin: make run-ag NIC=rtl8139
NIC ?= e1000e
run-ag: $(ISO) $(DISK)
	qemu-system-x86_64 -M q35 -m 256M -smp 4 -cdrom $(ISO) -serial stdio $(QEMU_DISK) $(QEMU_DEV) \
	    -nic user,model=$(NIC),hostfwd=tcp:127.0.0.1:8080-:80

clean:
	rm -rf $(BUILD)

# UEFI ile calistir (gercek bilgisayarlarin cogu boyle acilir). Gerekli: apt install ovmf
OVMF ?= /usr/share/OVMF/OVMF_CODE_4M.fd
run-uefi: $(ISO) $(DISK)
	qemu-system-x86_64 -M q35 -m 256M -smp 4 -cdrom $(ISO) -serial stdio $(QEMU_DISK) \
	    $(QEMU_DEV) -drive if=pflash,format=raw,readonly=on,file=$(OVMF)

# Otomatik deneme: acilir, komut yazar, ekran goruntusu alir
# 1) Disksiz: cekirdek kabugu, surec ve surucu testleri
# 2) Diskli (kalibin kopyasiyla): masaustu acilir, terminalde komutlar calisir ve
#    sonuclari dosyalara yazilir; oturum kapatilinca metin kabugunda dosyalar okunur.
TEST_GUI := {tuş:ctrl-alt-t}{bekle:1500}cd belgeler\ncat şiir.txt > /t1.txt\necho deneme yazısı > ağaç/yeni.txt\n\
say ağaç/yeni.txt > /t2.txt\nmkdir -p a/b/c\nrm -r a\nmerhaba bir iki > /t3.txt\ndosya-test > /t4.txt\n\
{bekle}{bekle}{bekle}{bekle}{bekle}çıkış\n{bekle}{git:47,780}{tık}{git:100,723}{tık}{bekle:3000}\
cat /t1.txt /t2.txt /t3.txt /t4.txt\n

# Test 3: eksikler. Ctrl+C (masaustu ve metin), pano (editor -> terminal), ikinci disk, cozunurluk.
# Asama 7 testi: masaustunden cikip metin ekraninda (cikti seri porta da gider) calisir
TEST_A7 := {git:47,780}{tık}{git:100,723}{tık}{bekle:3000}ag-test > /t1.txt\n{bekle:3000}\
indir http://10.0.2.2:8123/selam.txt /disk2/selam.txt\n{bekle:2000}cat /disk2/selam.txt /disk2/usb.txt /disk1/merhaba.txt\n\
cal /disk2/ton660.wav &\n{bekle:300}cal -ton 440 1500\n{bekle:2000}cat /t1.txt\n{bekle}ping -c 2 -6 fec0::2\n{bekle:3000}
TEST_A7_QEMU := --qemu=-machine --qemu=i8042=off \
    --qemu=-device --qemu=qemu-xhci,id=xhci --qemu=-device --qemu=usb-kbd,bus=xhci.0 --qemu=-device --qemu=usb-mouse,bus=xhci.0 \
    --qemu=-drive --qemu=file=$(BUILD)/test-usb.img,format=raw,if=none,id=usbdisk \
    --qemu=-device --qemu=usb-storage,drive=usbdisk,bus=xhci.0 \
    --qemu=-audiodev --qemu=wav,id=ses0,path=$(BUILD)/test-ses.wav \
    --qemu=-device --qemu=ich9-intel-hda --qemu=-device --qemu=hda-output,audiodev=ses0

TEST_TLS := {git:47,780}{tık}{git:100,723}{tık}{bekle:3000}ag-test\n{bekle:8000}mkdir -p /sistem\n\
echo 10.0.2.2 deneme.pyos baska.pyos > /sistem/hosts\nindir -ca /disk1/ca.pem https://deneme.pyos:8443/selam.txt -\n{bekle:4000}\
indir -ca /disk1/yanlis.pem https://deneme.pyos:8443/selam.txt -\n{bekle:3000}\
indir -ca /disk1/ca.pem https://baska.pyos:8443/selam.txt -\n{bekle:3000}\
indir -ca /disk1/ca.pem https://10.0.2.2:8443/selam.txt -\n{bekle:3000}indir https://deneme.pyos:8443/selam.txt -\n{bekle:4000}\
mkdir -p /www\necho ipv6 ile merhaba > /www/m.txt\nweb-sunucu 8080 /www &\n{bekle:1500}\
indir http://[fec0::5054:ff:fe12:3456]:8080/m.txt -\n{bekle:3000}ag-bilgi\n{bekle}kaydet /k.wav 1\n{bekle:3000}

TEST_USB := {git:47,780}{tık}{git:100,723}{tık}{bekle:3000}cat /disk1/dortk.txt\n{bekle}\
cp /disk1/dortk.txt /disk1/kopya.txt\n{bekle}\
{monitör:device_add usb-storage,id=u1,drive=stick,bus=xhci.0,port=1.3}{bekle:5000}cat /disk2/takilan.txt\n{bekle}\
echo yazildi > /disk2/yeni.txt\nçıkar /disk2\n{bekle:2000}{monitör:device_del u1}{bekle:3000}çıkar /disk1\n{bekle:2000}
TEST_USB_QEMU = --qemu=-device --qemu=qemu-xhci,id=xhci \
    --qemu=-device --qemu=usb-hub,bus=xhci.0,port=1 --qemu=-device --qemu=usb-kbd,bus=xhci.0,port=1.1 \
    --qemu=-drive --qemu=file=$(BUILD)/test-4k.img,format=raw,if=none,id=d4k --qemu=-device --qemu=usb-bot,id=bot,bus=xhci.0,port=1.2 \
    --qemu=-device --qemu=scsi-hd,bus=bot.0,drive=d4k,logical_block_size=4096,physical_block_size=4096 \
    --qemu=-drive --qemu=file=$(BUILD)/test-stick.img,format=raw,if=none,id=stick

TEST_FIX := {tuş:ctrl-alt-t}{bekle:1500}bekle 100\n{bekle:1500}{tuş:ctrl-c}{bekle:500}bekle -y 100\n{bekle:1500}{tuş:ctrl-c}{bekle:500}\
echo gui-ctrlc-tamam > /t5.txt\nls /disk1 > /t6.txt\ncat /disk1/merhaba.txt > /t7.txt\ndf > /t8.txt\n\
cp /disk1/merhaba.txt /kopya.txt\n{bekle}editor /t9.txt\n{bekle:2000}pano-tamam{tuş:ctrl-a}{tuş:ctrl-c}{tuş:ctrl-s}{bekle:500}{tuş:ctrl-q}{bekle:1000}\
echo {tuş:ctrl-shift-v} > /t10.txt\n{bekle}ekran\n{bekle:1500}{yukarı}{yukarı}\n{bekle:1500}{tuş:esc}{bekle}çıkış\n{bekle}\
{git:47,748}{tık}{git:100,695}{tık}{bekle:3000}bekle 100\n{bekle:1500}{tuş:ctrl-c}{bekle:500}echo metin-ctrlc-tamam\n\
cat /t5.txt /t6.txt /t7.txt /t8.txt /t10.txt /ekran.txt /kopya.txt\n

test: $(ISO) $(DISK)
	python3 tools/qemu_test.py $(ISO) $(BUILD)/test.png --smp 4 --settle 5 --type "test-bellek\nçalıştır merhaba hesap ipc-test fpu-test fpu-test fpu-test\n{bekle}{bekle}{bekle}test-sürücü\n{bekle}servisler\n" > $(BUILD)/test.log; \
	grep -q "Disk bulunamadı" $(BUILD)/test.log && grep -q "Yığın testi geçti" $(BUILD)/test.log && grep -q "hoşça kal" $(BUILD)/test.log \
	    && grep -q "asal bulundu" $(BUILD)/test.log && grep -q "test bitti" $(BUILD)/test.log \
	    && [ "$$(grep -c 'fpu-test.*TAMAM' $(BUILD)/test.log)" = 3 ] \
	    && grep -q "yeniden çalışıyor" $(BUILD)/test.log && grep -q "yeniden başlatma: 1" $(BUILD)/test.log \
	    && echo "TEST 1 BASARILI ($(BUILD)/test.png)" || (echo "TEST 1 BASARISIZ ($(BUILD)/test.log)"; exit 1)
	cp $(DISK) $(BUILD)/test-disk.img
	python3 tools/qemu_test.py $(ISO) $(BUILD)/test-disk.png --disk $(BUILD)/test-disk.img --smp 4 --settle 3 \
	    --wait "masaüstü hazır" --type "$(TEST_GUI)" > $(BUILD)/test-disk.log; \
	grep -q "QEMU HARDDISK" $(BUILD)/test-disk.log && grep -q "oturum kapatıldı" $(BUILD)/test-disk.log \
	    && grep -q "ışığa uzanır" $(BUILD)/test-disk.log \
	    && grep -q "1 satır       2 kelime" $(BUILD)/test-disk.log && grep -q "\[bir\] \[iki\]" $(BUILD)/test-disk.log \
	    && grep -q "dosya-test: 34/34" $(BUILD)/test-disk.log && ! grep -q "çöktü" $(BUILD)/test-disk.log \
	    && dd if=$(BUILD)/test-disk.img of=$(BUILD)/test-part.img bs=512 skip=2048 status=none \
	    && fsck.fat -n $(BUILD)/test-part.img > /dev/null \
	    && echo "TEST 2 BASARILI ($(BUILD)/test-disk.png)" || (echo "TEST 2 BASARISIZ ($(BUILD)/test-disk.log)"; exit 1)
	cp $(DISK) $(BUILD)/test-disk.img
	mkdir -p $(BUILD)/disk2 && echo "yedek diskten merhaba" > $(BUILD)/disk2/merhaba.txt
	LABEL=YEDEK python3 tools/mkdisk.py $(BUILD)/test-disk2.img $(DISK_SIZE) $(BUILD)/disk2
	python3 tools/qemu_test.py $(ISO) $(BUILD)/test-fix.png --disk $(BUILD)/test-disk.img --disk2 $(BUILD)/test-disk2.img \
	    --smp 4 --settle 3 --wait "masaüstü hazır" --type "$(TEST_FIX)" > $(BUILD)/test-fix.log; \
	grep -q '"YEDEK" /disk1 klasörüne bağlandı' $(BUILD)/test-fix.log && [ "$$(grep -c '\^C' $(BUILD)/test-fix.log)" -ge 1 ] \
	    && grep -q "^gui-ctrlc-tamam" $(BUILD)/test-fix.log && grep -q "^metin-ctrlc-tamam" $(BUILD)/test-fix.log \
	    && grep -q "^yedek diskten merhaba" $(BUILD)/test-fix.log && grep -q "^pano-tamam" $(BUILD)/test-fix.log \
	    && grep -q "^1024x768" $(BUILD)/test-fix.log && grep -q "çözünürlük 1024x768" $(BUILD)/test-fix.log \
	    && ! grep -q "çöktü" $(BUILD)/test-fix.log \
	    && dd if=$(BUILD)/test-disk.img of=$(BUILD)/test-part.img bs=512 skip=2048 status=none \
	    && fsck.fat -n $(BUILD)/test-part.img > /dev/null \
	    && dd if=$(BUILD)/test-disk2.img of=$(BUILD)/test-part.img bs=512 skip=2048 status=none \
	    && fsck.fat -n $(BUILD)/test-part.img > /dev/null \
	    && echo "TEST 3 BASARILI ($(BUILD)/test-fix.png)" || (echo "TEST 3 BASARISIZ ($(BUILD)/test-fix.log)"; exit 1)
	@# TEST 4 (Asama 7): PS/2 kapali (klavye ve fare USB'den), NVMe ve USB bellek, ag, ses
	cp $(DISK) $(BUILD)/test-disk.img
	mkdir -p $(BUILD)/disk-nvme $(BUILD)/disk-usb $(BUILD)/www
	echo "nvme diskten merhaba" > $(BUILD)/disk-nvme/merhaba.txt
	echo "usb bellekten merhaba" > $(BUILD)/disk-usb/usb.txt
	python3 tools/ton_wav.py $(BUILD)/disk-usb/ton660.wav 660 11025 8 1 2
	echo "agdan usb bellege merhaba" > $(BUILD)/www/selam.txt
	LABEL=NVME python3 tools/mkdisk.py $(BUILD)/test-nvme.img $(DISK_SIZE) $(BUILD)/disk-nvme
	LABEL=USBBELLEK python3 tools/mkdisk.py $(BUILD)/test-usb.img $(DISK_SIZE) $(BUILD)/disk-usb
	rm -f $(BUILD)/test-ses.wav
	timeout 150 python3 tools/yanki_sunucu.py 140 & Y=$$!; \
	timeout 150 python3 -m http.server 8123 --bind 127.0.0.1 --directory $(BUILD)/www > /dev/null 2>&1 & H=$$!; \
	sleep 1; \
	python3 tools/qemu_test.py $(ISO) $(BUILD)/test-a7.png --disk $(BUILD)/test-disk.img --nvme $(BUILD)/test-nvme.img \
	    --smp 4 --settle 3 --wait "masaüstü hazır" $(TEST_A7_QEMU) --type "$(TEST_A7)" > $(BUILD)/test-a7.log; \
	kill $$Y $$H 2>/dev/null; \
	grep -q "klavye: PS/2 denetleyicisi yok" $(BUILD)/test-a7.log && grep -q "usb: klavye:" $(BUILD)/test-a7.log \
	    && grep -q "nvme: disk1:" $(BUILD)/test-a7.log && grep -q "usb: disk2:" $(BUILD)/test-a7.log \
	    && grep -q '"USBBELLEK" /disk2' $(BUILD)/test-a7.log && grep -q "oturum kapatıldı" $(BUILD)/test-a7.log \
	    && grep -q "ag-test: 10/10 geçti" $(BUILD)/test-a7.log && grep -q "^agdan usb bellege merhaba" $(BUILD)/test-a7.log \
	    && grep -q "^nvme diskten merhaba" $(BUILD)/test-a7.log && grep -q "^usb bellekten merhaba" $(BUILD)/test-a7.log \
	    && grep -q "ses: Intel HDA" $(BUILD)/test-a7.log && ! grep -q "çöktü" $(BUILD)/test-a7.log \
	    && grep -q "fec0::2: sıra=2" $(BUILD)/test-a7.log \
	    && python3 tools/wav_frekans.py $(BUILD)/test-ses.wav -birlikte 440 660 \
	    && dd if=$(BUILD)/test-usb.img of=$(BUILD)/test-part.img bs=512 skip=2048 status=none \
	    && fsck.fat -n $(BUILD)/test-part.img > /dev/null \
	    && dd if=$(BUILD)/test-nvme.img of=$(BUILD)/test-part.img bs=512 skip=2048 status=none \
	    && fsck.fat -n $(BUILD)/test-part.img > /dev/null \
	    && echo "TEST 4 BASARILI ($(BUILD)/test-a7.png)" || (echo "TEST 4 BASARISIZ ($(BUILD)/test-a7.log)"; exit 1)
	@# TEST 5: Realtek RTL8139 ag karti (yoklamali surucu) ve HTTPS: kendi kok sertifikamiz,
	@# "deneme.pyos" ve 10.0.2.2 icin sertifikali yerel HTTPS sunucusu. Dogru kokle adla ve IP ile
	@# iner; baska kokle, sertifikada olmayan adla ya da bilgisayarin kokleriyle reddedilir.
	@# Sonra IPv6: SLAAC adresi ve kendi IPv6 adresindeki web sunucusundan indirme.
	@# Sonra ses kaydi (giris sessiz: "none" ses arka ucu).
	cp $(DISK) $(BUILD)/test-disk.img
	mkdir -p $(BUILD)/tls $(BUILD)/disk-tls
	cd $(BUILD)/tls && openssl req -x509 -newkey rsa:2048 -nodes -keyout ca.key -out ca.pem -days 30 \
	    -subj "/CN=PyOs Deneme Koku" -addext "basicConstraints=critical,CA:TRUE" 2>/dev/null \
	    && openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -keyout yanlis.key -out yanlis.pem \
	       -days 30 -subj "/CN=Baska Kok" -addext "basicConstraints=critical,CA:TRUE" 2>/dev/null \
	    && openssl req -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -keyout srv.key -out srv.csr \
	       -subj "/CN=deneme.pyos" 2>/dev/null \
	    && printf "subjectAltName=DNS:deneme.pyos,IP:10.0.2.2\nextendedKeyUsage=serverAuth\n" > ext.cnf \
	    && openssl x509 -req -in srv.csr -CA ca.pem -CAkey ca.key -CAcreateserial -out srv.pem -days 10 \
	       -extfile ext.cnf 2>/dev/null \
	    && cat srv.pem ca.pem > zincir.pem && cp ca.pem yanlis.pem ../disk-tls/
	LABEL=SERTIFIKA python3 tools/mkdisk.py $(BUILD)/test-tls.img $(DISK_SIZE) $(BUILD)/disk-tls
	timeout 120 python3 tools/yanki_sunucu.py 110 & Y=$$!; \
	timeout 120 python3 tools/https_sunucu.py $(BUILD)/www $(BUILD)/tls/zincir.pem $(BUILD)/tls/srv.key 8443 > /dev/null 2>&1 & H=$$!; \
	sleep 1; \
	python3 tools/qemu_test.py $(ISO) $(BUILD)/test-rtl.png --disk $(BUILD)/test-disk.img --disk2 $(BUILD)/test-tls.img \
	    --smp 4 --settle 3 --wait "masaüstü hazır" --qemu=-nic --qemu=user,model=rtl8139 \
	    --qemu=-audiodev --qemu=none,id=ses0 --qemu=-device --qemu=ich9-intel-hda --qemu=-device --qemu=hda-duplex,audiodev=ses0 \
	    --type "$(TEST_TLS)" > $(BUILD)/test-rtl.log; \
	kill $$Y $$H 2>/dev/null; \
	grep -q "rtl8139: Realtek RTL8139" $(BUILD)/test-rtl.log && grep -q "ag-test: 10/10 geçti" $(BUILD)/test-rtl.log \
	    && [ "$$(grep -c '^agdan usb bellege merhaba' $(BUILD)/test-rtl.log)" -ge 2 ] \
	    && grep -q "güvenilir bir köke bağlanmıyor" $(BUILD)/test-rtl.log \
	    && grep -q "sertifika bu adrese ait değil" $(BUILD)/test-rtl.log \
	    && grep -q "/k.wav yazıldı" $(BUILD)/test-rtl.log \
	    && grep -q "^ipv6 ile merhaba" $(BUILD)/test-rtl.log && grep -q "fec0::5054:ff:fe12:3456 (SLAAC)" $(BUILD)/test-rtl.log \
	    && [ "$$(grep -c 'güvenilir bir köke bağlanmıyor' $(BUILD)/test-rtl.log)" -ge $(if $(CA_BUNDLE),2,1) ] \
	    && ! grep -q "çöktü" $(BUILD)/test-rtl.log \
	    && echo "TEST 5 BASARILI ($(BUILD)/test-rtl.png)" || (echo "TEST 5 BASARISIZ ($(BUILD)/test-rtl.log)"; exit 1)
	@# TEST 6: USB hub; hub'in arkasinda klavye ve 4 KiB sektorlu disk; calisirken bellek takma,
	@# yazma, guvenle cikarma ve cekme. Sonunda iki diskin dosya sistemi denetlenir.
	cp $(DISK) $(BUILD)/test-disk.img
	mkdir -p $(BUILD)/disk-4k $(BUILD)/disk-stick
	echo "dort kilobaytlik diskten merhaba" > $(BUILD)/disk-4k/dortk.txt
	echo "sonradan takilan bellekten merhaba" > $(BUILD)/disk-stick/takilan.txt
	python3 tools/disk4k.py $(BUILD)/test-4k.img $(BUILD)/disk-4k/dortk.txt
	LABEL=TAKILAN python3 tools/mkdisk.py $(BUILD)/test-stick.img $(DISK_SIZE) $(BUILD)/disk-stick
	python3 tools/qemu_test.py $(ISO) $(BUILD)/test-usb.png --disk $(BUILD)/test-disk.img --smp 4 --settle 3 \
	    --wait "masaüstü hazır" $(TEST_USB_QEMU) --type "$(TEST_USB)" > $(BUILD)/test-hub.log
	grep -q "usb: hub:" $(BUILD)/test-hub.log && grep -q "4 KiB blok" $(BUILD)/test-hub.log \
	    && grep -q "^dort kilobaytlik diskten merhaba" $(BUILD)/test-hub.log \
	    && grep -q "^sonradan takilan bellekten merhaba" $(BUILD)/test-hub.log \
	    && grep -q "/disk2 güvenle çıkarılabilir" $(BUILD)/test-hub.log && grep -q "çıkarıldı" $(BUILD)/test-hub.log \
	    && grep -q "/disk1 güvenle çıkarılabilir" $(BUILD)/test-hub.log && ! grep -q "çöktü" $(BUILD)/test-hub.log \
	    && dd if=$(BUILD)/test-stick.img of=$(BUILD)/test-part.img bs=512 skip=2048 status=none \
	    && fsck.fat -n $(BUILD)/test-part.img > /dev/null \
	    && dd if=$(BUILD)/test-4k.img of=$(BUILD)/test-part.img bs=4096 skip=256 status=none \
	    && fsck.fat -n $(BUILD)/test-part.img > /dev/null \
	    && echo "TEST 6 BASARILI ($(BUILD)/test-usb.png)" || (echo "TEST 6 BASARISIZ ($(BUILD)/test-hub.log)"; exit 1)

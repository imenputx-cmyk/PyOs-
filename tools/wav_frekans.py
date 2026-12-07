#!/usr/bin/env python3
"""wav_frekans.py - QEMU'nun kaydettigi ses dosyasinda (-audiodev wav) en baskin
frekansi bulur. Test, "cal -ton 440" komutunun gercekten 440 Hz cikardigini boyle anlar.

Kullanim: wav_frekans.py kayit.wav [en_az_Hz en_cok_Hz]
Aralik verilirse frekans araliktaysa 0, degilse 1 ile cikar."""
import struct, sys

data = open(sys.argv[1], 'rb').read()
# QEMU kapatilirken baslik guncellenmemis olabilir: bicimi baslikdan, veriyi 44. bayttan al
channels, rate, bits = struct.unpack('<H', data[22:24])[0], struct.unpack('<I', data[24:28])[0], struct.unpack('<H', data[34:36])[0]
if bits != 16:
    sys.exit('wav_frekans: sadece 16 bit')
pcm = data[44:]
frames = len(pcm) // (2 * channels)
left = struct.unpack(f'<{frames * channels}h', pcm[:frames * channels * 2])[0::channels]

window = rate // 10
found = []
for start in range(0, frames - window, window):
    seg = left[start:start + window]
    if max(abs(v) for v in seg) < 1000:
        continue                                    # sessiz
    crossings = sum(1 for a, b in zip(seg, seg[1:]) if a < 0 <= b)
    found.append(crossings * rate / window)
if not found:
    print('wav_frekans: ses yok')
    sys.exit(1)
found.sort()
freq = found[len(found) // 2]
print(f'wav_frekans: {freq:.0f} Hz ({len(found) / 10:.1f} sn ses)')
if len(sys.argv) >= 4:
    sys.exit(0 if float(sys.argv[2]) <= freq <= float(sys.argv[3]) else 1)

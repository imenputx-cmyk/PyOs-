#!/usr/bin/env python3
"""ton_wav.py - Verilen frekansta bir sinus sesi iceren WAV dosyasi yazar.
Ses surucusunun farkli ornekleme hizlarini ve bicimleri dogru cevirdigini denemek icin.

Kullanim: ton_wav.py cikti.wav frekans_Hz hiz_Hz bit(8|16) kanal(1|2) sure_sn"""
import math, struct, sys

out, hz, rate, bits, ch, secs = sys.argv[1], float(sys.argv[2]), int(sys.argv[3]), int(sys.argv[4]), int(sys.argv[5]), float(sys.argv[6])
n = int(rate * secs)
frames = bytearray()
for i in range(n):
    env = min(1.0, i / (0.005 * rate), (n - i) / (0.005 * rate))
    v = env * math.sin(2 * math.pi * hz * i / rate) * 0.45
    for _ in range(ch):
        frames += bytes([int(128 + 127 * v)]) if bits == 8 else struct.pack('<h', int(32767 * v))
fsize = ch * bits // 8
hdr = b'RIFF' + struct.pack('<I', 36 + len(frames)) + b'WAVE'
hdr += b'fmt ' + struct.pack('<IHHIIHH', 16, 1, ch, rate, rate * fsize, fsize, bits)
hdr += b'data' + struct.pack('<I', len(frames))
open(out, 'wb').write(hdr + frames)

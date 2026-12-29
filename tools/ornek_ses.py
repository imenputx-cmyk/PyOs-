#!/usr/bin/env python3
"""ornek_ses.py - Diske konacak ornek ses dosyasini (WAV) olusturur.

Beethoven'in "Neseye Ovgu" ezgisinin ilk iki dizesi (telif hakki yok), 22050 Hz,
tek kanal, 16 bit. Her nota bir sinus dalgasi; tikirti olmasin diye basi ve sonu
yumusak acilip kapanir.

Kullanim: ornek_ses.py cikti.wav"""
import math, struct, sys, wave

RATE = 22050
NOTES = {'C4': 261.63, 'D4': 293.66, 'E4': 329.63, 'F4': 349.23, 'G4': 392.00}
TUNE = ('E4 E4 F4 G4 G4 F4 E4 D4 C4 C4 D4 E4 E4. D4- D4: '
        'E4 E4 F4 G4 G4 F4 E4 D4 C4 C4 D4 E4 D4. C4- C4:').split()
BEAT = 0.32                                     # saniye

samples = []
for tok in TUNE:
    length = BEAT
    if tok.endswith('.'): length, tok = BEAT * 1.5, tok[:-1]
    elif tok.endswith('-'): length, tok = BEAT * 0.5, tok[:-1]
    elif tok.endswith(':'): length, tok = BEAT * 2, tok[:-1]
    f, n = NOTES[tok], int(RATE * length)
    for i in range(n):
        t = i / RATE
        env = min(1.0, i / (0.01 * RATE), (n - i) / (0.04 * RATE))
        v = math.sin(2 * math.pi * f * t) + 0.3 * math.sin(4 * math.pi * f * t)   # biraz harmonik
        samples.append(int(9000 * env * v))

with wave.open(sys.argv[1], 'wb') as w:
    w.setnchannels(1); w.setsampwidth(2); w.setframerate(RATE)
    w.writeframes(struct.pack(f'<{len(samples)}h', *samples))

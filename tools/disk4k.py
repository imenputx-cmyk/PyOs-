#!/usr/bin/env python3
"""disk4k.py - 4 KiB sektorlu USB disk denemesi icin kalip: MBR (LBA'lar 4 KiB'lik)
ve 1 MiB'den itibaren 4096 baytlik sektorlu FAT32 bolumu.

Kullanim: disk4k.py cikti.img dosya...   (dosyalar kok klasore kopyalanir)"""
import os, struct, subprocess, sys

out, files = sys.argv[1], sys.argv[2:]
SECTOR, START, TOTAL = 4096, 256, 16384          # 64 MiB, bolum 1 MiB'den baslar
part = out + '.bolum'
with open(part, 'wb') as f:
    f.truncate((TOTAL - START) * SECTOR)
subprocess.run(['mkfs.fat', '-F', '32', '-S', str(SECTOR), '-s', '1', '-n', 'DORTK', part],
               check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
env = dict(os.environ, MTOOLS_SKIP_CHECK='1', LC_ALL='C.UTF-8')
for path in files:
    subprocess.run(['mcopy', '-i', part, path, '::'], check=True, env=env)
mbr = bytearray(SECTOR)
mbr[446:462] = struct.pack('<B3sB3sII', 0, b'\xfe\xff\xff', 0x0C, b'\xfe\xff\xff', START, TOTAL - START)
mbr[510:512] = b'\x55\xaa'
with open(out, 'wb') as f, open(part, 'rb') as p:
    f.truncate(TOTAL * SECTOR)
    f.write(mbr)
    f.seek(START * SECTOR)
    f.write(p.read())
os.remove(part)

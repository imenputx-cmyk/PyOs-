#!/usr/bin/env python3
"""mkdisk.py - PyOs ++ icin FAT32 disk kalibi olusturur.

Gercek bir disk gibi: ilk sektorde MBR bolum tablosu, 1 MiB'den itibaren
tek bir FAT32 bolumu. Programlar /bin klasorune, disk/ klasorundekiler koke kopyalanir.

Kullanim: mkdisk.py cikti.img boyut_MiB disk_klasoru program1 program2 ... [/hedef/yol=kaynak ...]
("=" iceren argumanlar program degil, diske eklenecek baska dosyalardir; orn. olusturulan ses dosyasi.)
Gerekenler: mkfs.fat (dosfstools) ve mcopy (mtools)."""
import os, re, struct, subprocess, sys, tempfile

out, size_mib, tree, rest = sys.argv[1], int(sys.argv[2]), sys.argv[3], sys.argv[4:]
programs = [a for a in rest if '=' not in a]
extras = [a.split('=', 1) for a in rest if '=' in a]
SECTOR, START = 512, 2048                       # bolum 1 MiB'den baslar
total = size_mib * 1024 * 1024 // SECTOR

with open(out, 'wb') as f:
    f.truncate(total * SECTOR)
    mbr = bytearray(SECTOR)
    # Bolum girdisi: etkin degil, tur 0x0C (FAT32, LBA), baslangic ve uzunluk sektor olarak
    entry = struct.pack('<B3sB3sII', 0x00, b'\xfe\xff\xff', 0x0C, b'\xfe\xff\xff', START, total - START)
    mbr[446:446 + 16] = entry
    mbr[510:512] = b'\x55\xaa'
    f.write(mbr)

subprocess.run(['mkfs.fat', '-F', '32', '-n', os.environ.get('LABEL', 'PYOS'), '--offset', str(START), out,
                str((total - START) * SECTOR // 1024)], check=True, stdout=subprocess.DEVNULL)
img = f'{out}@@{START * SECTOR}'
env = dict(os.environ, MTOOLS_SKIP_CHECK='1', LC_ALL='C.UTF-8')   # mtools adlari UTF-8 okusun

# mtools'un bir eksigi: "şiir.txt" gibi tamami kucuk (ya da buyuk) harfli bir
# ada uzun ad (LFN) yazmaz, ş'yi sessizce s yapar. Bu yuzden boyle adlari once
# harf buyuklugu karisik bir gecici adla ("Şiir.txt") yazdirip, ardindan diskteki
# uzun ad girdilerini gercek adla degistiriyoruz. Ad uzunlugu ayni kalir, kisa ad
# ve saglama toplami (checksum) degismez.
def placeholder(name):
    if name.isascii(): return None
    base = name.rsplit('.', 1)[0] if '.' in name[1:] else name
    cased = [c for c in base if c.lower() != c.upper()]
    if any(c.islower() for c in cased) and any(c.isupper() for c in cased): return None  # zaten karisik
    for i, c in enumerate(base):
        t = c.swapcase()
        if t != c and len(t) == 1 and len(t.encode('utf-16-le')) == len(c.encode('utf-16-le')):
            return name[:i] + t + name[i + 1:]
    print(f'mkdisk: uyarı: "{name}" uzun adla yazılamayabilir', file=sys.stderr)
    return None

def lfn_entries(name):
    units = list(struct.unpack(f'<{len(name.encode("utf-16-le")) // 2}H', name.encode('utf-16-le')))
    if len(units) % 13: units += [0] + [0xFFFF] * (12 - len(units) % 13)
    parts = [units[i:i + 13] for i in range(0, len(units), 13)]
    out = []
    for k in range(len(parts), 0, -1):           # diskte son parca once gelir
        c = parts[k - 1]
        order = k | (0x40 if k == len(parts) else 0)
        out.append((struct.pack('<B5H', order, *c[:5]) + b'\x0f\x00',
                    struct.pack('<6HH2H', *c[5:11], 0, *c[11:13])))
    return out

def fix_name(real, fake):
    pattern = b''.join(re.escape(a) + b'(.)' + re.escape(b) for a, b in lfn_entries(fake))
    with open(out, 'r+b') as f:
        data = f.read()
        found = list(re.finditer(pattern, data, re.DOTALL))
        if len(found) != 1: sys.exit(f'mkdisk: "{fake}" uzun adı diskte bulunamadı')
        m = found[0]
        fixed = b''.join(a + m.group(1) + b for a, b in lfn_entries(real))
        f.seek(m.start()); f.write(fixed)

def put(path, src=None):
    """src verilirse dosya kopyalar, yoksa klasor olusturur."""
    folder, name = path.rsplit('/', 1)
    fake = placeholder(name)
    target = f'::{folder}/{fake or name}'
    if src: subprocess.run(['mcopy', '-o', '-i', img, src, target], check=True, env=env)
    else:   subprocess.run(['mmd', '-i', img, target], check=True, env=env)
    if fake: fix_name(name, fake)

put('/bin')
with tempfile.TemporaryDirectory() as tmp:
    for p in programs:                          # hata ayiklama bilgisini at: dosyalar kuculur
        small = os.path.join(tmp, os.path.basename(p))
        subprocess.run(['strip', '--strip-debug', p, '-o', small], check=True)
        put(f'/bin/{os.path.basename(p)}', small)
made = {'', '/bin'}
for root, dirs, files in os.walk(tree):
    rel = os.path.relpath(root, tree)
    prefix = '' if rel == '.' else '/' + rel.replace(os.sep, '/')
    for d in sorted(dirs):
        put(f'{prefix}/{d}'); made.add(f'{prefix}/{d}')
    for fn in sorted(files):
        put(f'{prefix}/{fn}', os.path.join(root, fn))
for dest, src in extras:
    parts = dest.strip('/').split('/')
    for i in range(1, len(parts)):              # eksik klasorleri ac
        folder = '/' + '/'.join(parts[:i])
        if folder not in made: put(folder); made.add(folder)
    put('/' + '/'.join(parts), src)

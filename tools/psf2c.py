#!/usr/bin/env python3
"""PSF (PC Screen Font) dosyasini C koduna cevirir.

Cikti iki tablo icerir:
  font_glyphs[N][16]  : her karakterin 8x16 piksel deseni
  font_map[]          : (Unicode kod noktasi -> glyph numarasi), siralanmis
Boylece cekirdek UTF-8 metni (Turkce karakterler dahil) cizebilir.
"""
import gzip, struct, sys

data = gzip.open(sys.argv[1]).read()
umap = {}
if data[:4] == b'\x72\xb5\x4a\x86':                       # PSF2
    _, _, hdr, flags, n, size, h, w = struct.unpack('<8I', data[:32])
    glyphs = data[hdr:hdr + n * size]
    if flags & 1:
        for idx, entry in enumerate(data[hdr + n * size:].split(b'\xff')[:n]):
            for ch in entry.split(b'\xfe')[0].decode('utf-8', 'ignore'):
                umap.setdefault(ord(ch), idx)
elif data[:2] == b'\x36\x04':                              # PSF1
    mode, h = data[2], data[3]
    w, size, n = 8, h, 512 if mode & 1 else 256
    glyphs = data[4:4 + n * size]
    if mode & 2:
        table = data[4 + n * size:]
        idx = i = 0
        while idx < n and i + 1 < len(table):
            v = struct.unpack_from('<H', table, i)[0]; i += 2
            if v == 0xFFFF: idx += 1
            elif v != 0xFFFE: umap.setdefault(v, idx)
else:
    sys.exit("bilinmeyen font formati")
assert w == 8 and h == 16, (w, h)

out = ["/* Otomatik uretildi: tools/psf2c.py (X11 'Fixed' font, kamu mali). Elle duzenlemeyin. */",
       "#include <font.h>",
       "",
       f"const uint8_t font_glyphs[{n}][16] = {{"]
for g in range(n):
    rows = glyphs[g * size:(g + 1) * size]
    out.append("    {" + ", ".join(f"0x{b:02x}" for b in rows) + "},")
out += ["};", "", "const struct font_map_entry font_map[] = {"]
for cp in sorted(umap):
    out.append(f"    {{0x{cp:04x}, {umap[cp]}}},")
out += ["};", f"const uint32_t font_map_len = {len(umap)};"]
print("\n".join(out))

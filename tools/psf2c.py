#!/usr/bin/env python3
"""PSF (PC Screen Font) dosyasini C dizisine cevirir: ASCII 0..127, 8x16."""
import gzip, struct, sys

data = gzip.open(sys.argv[1]).read()
if data[:4] == b'\x72\xb5\x4a\x86':          # PSF2
    _, _, hdr, flags, n, size, h, w = struct.unpack('<8I', data[:32])
    glyphs = data[hdr:hdr + n * size]
    table = data[hdr + n * size:]
    unicode_map = {}
    if flags & 1:
        idx = 0
        for entry in table.split(b'\xff')[:n]:
            for ch in entry.split(b'\xfe')[0].decode('utf-8', 'ignore'):
                unicode_map.setdefault(ord(ch), idx)
            idx += 1
elif data[:2] == b'\x36\x04':                # PSF1
    mode, h = data[2], data[3]
    w, size, n = 8, h, 512 if mode & 1 else 256
    glyphs = data[4:4 + n * size]
    unicode_map = {}
    if mode & 2:
        table = data[4 + n * size:]
        idx, i = 0, 0
        while idx < n and i + 1 < len(table):
            v = struct.unpack_from('<H', table, i)[0]; i += 2
            if v == 0xFFFF: idx += 1
            elif v != 0xFFFE: unicode_map.setdefault(v, idx)
else:
    sys.exit("bilinmeyen font formati")
assert w == 8 and h == 16, (w, h)

out = ["/* Otomatik uretildi: tools/psf2c.py (X11 'Fixed' font, kamu mali) */",
       "#include <stdint.h>",
       "const uint8_t font8x16[128][16] = {"]
for c in range(128):
    g = unicode_map.get(c)
    rows = glyphs[g * size:(g + 1) * size] if g is not None else bytes(16)
    out.append("    {" + ", ".join(f"0x{b:02x}" for b in rows) + "},")
out.append("};")
print("\n".join(out))

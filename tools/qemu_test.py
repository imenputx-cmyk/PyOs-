#!/usr/bin/env python3
"""PyOs ++ otomatik deneme araci.

ISO'yu ekransiz QEMU'da acar, istenen metni Turkce Q klavyeden yaziliyormus gibi
gonderir ve ekran goruntusunu kaydeder.

Ornek:
    python3 tools/qemu_test.py build/pyos.iso ekran.png --type "bilgi\\n{bekle}bellek\\n"
"""
import argparse, os, socket, subprocess, sys, tempfile, time

# Turkce Q'daki karakter -> QEMU tus adi (ABD klavyesindeki ayni fiziksel tus)
TR_KEYS = {
    'i': 'apostrophe', 'ı': 'i', 'ğ': 'bracket_left', 'ü': 'bracket_right',
    'ş': 'semicolon', 'ö': 'comma', 'ç': 'dot', '-': 'equal', '.': 'slash',
    ',': 'backslash', ' ': 'spc', '\n': 'ret', '*': 'minus', '"': 'grave_accent',
    'İ': 'shift-apostrophe', 'I': 'shift-i', 'Ğ': 'shift-bracket_left', 'Ü': 'shift-bracket_right',
    'Ş': 'shift-semicolon', 'Ö': 'shift-comma', 'Ç': 'shift-dot', '_': 'shift-equal',
    ':': 'shift-slash', '?': 'shift-minus', '!': 'shift-1', '\b': 'backspace',
    '<': 'less', '>': 'shift-less', '/': 'shift-7', '=': 'shift-0', "'": 'shift-2',
    '\t': 'tab', '\x03': 'ctrl-c',
    '\ue000': 'up', '\ue001': 'down', '\ue002': 'left', '\ue003': 'right',
    '+': 'shift-4', '%': 'shift-5', '&': 'shift-6', '(': 'shift-8', ')': 'shift-9',
}

def key_for(ch):
    if ch in TR_KEYS: return TR_KEYS[ch]
    if 'a' <= ch <= 'z' or '0' <= ch <= '9': return ch
    if 'A' <= ch <= 'Z': return 'shift-' + ch.lower()
    sys.exit(f"desteklenmeyen karakter: {ch!r}")

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('iso'); ap.add_argument('screenshot')
    ap.add_argument('--type', default='', help='yazilacak metin (\\n = Enter)')
    ap.add_argument('--wait', default='Acilis tamamlandi', help='seri portta beklenecek metin')
    ap.add_argument('--smp', default='4')
    ap.add_argument('--settle', type=float, default=1.0, help='yazdiktan sonra beklenecek saniye')
    ap.add_argument('--disk', help='SATA diski olarak takilacak kalip (degistirilir!)')
    ap.add_argument('--uefi', help='UEFI aygit yazilimi (OVMF) dosyasi')
    args = ap.parse_args()

    tmp = tempfile.mkdtemp()
    mon, serial = os.path.join(tmp, 'mon.sock'), os.path.join(tmp, 'serial.log')
    qemu = subprocess.Popen(['qemu-system-x86_64', '-M', 'q35', '-m', '256M', '-smp', args.smp,
        '-cdrom', args.iso, '-boot', 'd', '-display', 'none', '-serial', f'file:{serial}',
        '-monitor', f'unix:{mon},server,nowait', '-no-reboot']
        + (['-drive', f'file={args.disk},format=raw,if=none,id=disk0',
            '-device', 'ide-hd,drive=disk0,bus=ide.0'] if args.disk else [])
        + (['-drive', f'if=pflash,format=raw,readonly=on,file={args.uefi}'] if args.uefi else []))
    try:
        for _ in range(300):
            time.sleep(0.1)
            if os.path.exists(serial) and args.wait in open(serial, errors='replace').read(): break
        else:
            print("UYARI: acilis mesaji gelmedi", file=sys.stderr)
        s = socket.socket(socket.AF_UNIX); s.connect(mon); time.sleep(0.2)
        text = args.type.encode().decode('unicode_escape').encode('latin-1').decode('utf-8')
        for tok, ch in (('{yukarı}', '\ue000'), ('{aşağı}', '\ue001'), ('{sol}', '\ue002'), ('{sağ}', '\ue003')):
            text = text.replace(tok, ch)            # ok tuslari
        # "{bekle}" yazilan yerde 1 saniye durulur (orn. surucu yeniden baslarken)
        for part_i, part in enumerate(text.split('{bekle}')):
            if part_i: time.sleep(1.0)
            for ch in part:
                s.sendall(f"sendkey {key_for(ch)}\n".encode()); time.sleep(0.04)
        time.sleep(args.settle)
        ppm = os.path.join(tmp, 'screen.ppm')
        s.sendall(f"screendump {ppm}\n".encode()); time.sleep(1.0)
        try:
            from PIL import Image
            Image.open(ppm).save(args.screenshot)
        except ImportError:
            os.replace(ppm, args.screenshot)
    finally:
        qemu.kill(); qemu.wait()
        print(open(serial, errors='replace').read())

if __name__ == '__main__':
    main()

#!/usr/bin/env python3
"""PyOs ++ otomatik deneme araci.

ISO'yu ekransiz QEMU'da acar, istenen metni Turkce Q klavyeden yaziliyormus gibi
gonderir ve ekran goruntusunu kaydeder.

Ornek:
    python3 tools/qemu_test.py build/pyos.iso ekran.png --type "bilgi\\n{bekle}bellek\\n"
"""
import argparse, os, re, socket, subprocess, sys, tempfile, time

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
    '[': 'alt_r-8', ']': 'alt_r-9',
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
    ap.add_argument('--disk2', help='ikinci SATA diski (disk1)')
    ap.add_argument('--nvme', action='append', default=[], help='NVMe diski olarak takilacak kalip (birden cok olabilir)')
    ap.add_argument('--qemu', action='append', default=[], help='QEMU\'ya eklenecek arguman (ornek: --qemu=-nic --qemu=user)')
    ap.add_argument('--uefi', help='UEFI aygit yazilimi (OVMF) dosyasi')
    ap.add_argument('--vga', help='ekran karti (ornek: none,bochs-display ya da virtio)')
    ap.add_argument('--screen-w', type=int, default=1280)
    ap.add_argument('--screen-h', type=int, default=800)
    args = ap.parse_args()

    tmp = tempfile.mkdtemp()
    mon, serial = os.path.join(tmp, 'mon.sock'), os.path.join(tmp, 'serial.log')
    qemu = subprocess.Popen(['qemu-system-x86_64', '-M', 'q35', '-m', '256M', '-smp', args.smp,
        '-cdrom', args.iso, '-boot', 'd', '-display', 'none', '-serial', f'file:{serial}',
        '-monitor', f'unix:{mon},server,nowait', '-no-reboot']
        + (['-drive', f'file={args.disk},format=raw,if=none,id=disk0',
            '-device', 'ide-hd,drive=disk0,bus=ide.0'] if args.disk else [])
        + (['-drive', f'file={args.disk2},format=raw,if=none,id=disk1',
            '-device', 'ide-hd,drive=disk1,bus=ide.1'] if args.disk2 else [])
        + (['-drive', f'if=pflash,format=raw,readonly=on,file={args.uefi}'] if args.uefi else [])
        + [a for i, n in enumerate(args.nvme) for a in
           ('-drive', f'file={n},format=raw,if=none,id=nvm{i}', '-device', f'nvme,serial=PYOS{i},drive=nvm{i}')]
        + args.qemu
        + ((['-vga', 'none', '-device', args.vga.split(',', 1)[1]] if args.vga.startswith('none,')
            else ['-vga', args.vga]) if args.vga else []))
    try:
        for _ in range(300):
            time.sleep(0.1)
            if os.path.exists(serial) and args.wait in open(serial, errors='replace').read(): break
        else:
            print("UYARI: acilis mesaji gelmedi", file=sys.stderr)
        s = socket.socket(socket.AF_UNIX); s.connect(mon); time.sleep(0.2)
        text = args.type.encode().decode('unicode_escape').encode('latin-1').decode('utf-8')
        send = lambda cmd: (s.sendall((cmd + "\n").encode()), time.sleep(0.04))
        pos = [args.screen_w // 2, args.screen_h // 2]   # pencere sunucusu imleci ortada baslatir
        # Ozel isaretler: {bekle} 1 sn, {bekle:300} 300 ms, {yukarı} {aşağı} {sol} {sağ} oklar,
        # {tuş:ctrl-alt-t} herhangi bir tus birlesimi, {git:x,y} imleci ekranda (x,y)'ye goturur,
        # {tık} {çifttık} {sağtık} fare dugmeleri, {bas} ... {bırak} basili tutup surukleme,
        # {monitör:device_del u1} QEMU monitorune ham komut.
        for part in re.split(r'(\{[^}]*\})', text):
            if not part: continue
            if part.startswith('{') and part.endswith('}'):
                tok = part[1:-1]
                name, _, arg = tok.partition(':')
                if name == 'bekle': time.sleep(int(arg) / 1000 if arg else 1.0)
                elif name in ('yukarı', 'aşağı', 'sol', 'sağ'):
                    send("sendkey " + {'yukarı': 'up', 'aşağı': 'down', 'sol': 'left', 'sağ': 'right'}[name])
                elif name == 'tuş': send("sendkey " + arg)
                elif name == 'monitör': send(arg); time.sleep(0.3)   # ham QEMU komutu (orn. device_add)
                elif name == 'git':
                    x, y = (int(v) for v in arg.split(','))
                    dx, dy = x - pos[0], y - pos[1]
                    while dx or dy:                  # buyuk hareketleri parcala
                        sx = max(-100, min(100, dx)); sy = max(-100, min(100, dy))
                        send(f"mouse_move {sx} {sy}"); dx -= sx; dy -= sy
                    pos[:] = [x, y]
                    time.sleep(0.15)
                elif name in ('tık', 'çifttık', 'sağtık'):
                    button = 2 if name == 'sağtık' else 1
                    for _ in range(2 if name == 'çifttık' else 1):
                        send(f"mouse_button {button}"); time.sleep(0.05)
                        send("mouse_button 0"); time.sleep(0.08)
                    time.sleep(0.3)
                elif name == 'bas': send("mouse_button 1"); time.sleep(0.15)
                elif name == 'bırak': send("mouse_button 0"); time.sleep(0.3)
                else: sys.exit(f"bilinmeyen isaret: {part}")
                continue
            for ch in part: send(f"sendkey {key_for(ch)}")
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

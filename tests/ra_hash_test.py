#!/usr/bin/env python3
# Written by NFG.
"""Disc-free test for scripts/ra_hash.py: the RetroAchievements hash of synthetic PS1 and PS2 discs, from the image and
from every unpacked folder format, against MD5 worked out by hand from rcheevos' rule (boot name, then the program)."""
import hashlib
import io
import os
import shutil
import struct
import sys
import tempfile

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(REPO_ROOT, 'scripts'))
import mkiso  # noqa: E402
import ra_hash  # noqa: E402

SECTOR = 2048
FAILS = []


def check(cond, what, detail=''):
    print(('ok   ' if cond else 'FAIL ') + what + ('' if cond or not detail else '\n' + detail))
    if not cond:
        FAILS.append(what)


def to_raw_mode2(iso):
    """A 2048-byte sector image as a 2352-byte Mode 2 Form 1 BIN (sync, header, subheader, data, zeroed EDC/ECC)."""
    out = bytearray()
    for i in range(len(iso) // SECTOR):
        s = bytearray(2352)
        s[0:12] = ra_hash.SYNC
        s[15] = 2
        s[16:24] = bytes([0, 0, 8, 0]) * 2
        s[24:24 + SECTOR] = iso[i * SECTOR:(i + 1) * SECTOR]
        out += s
    return bytes(out)


def entries(iso_path):
    import disc
    img = disc.Image(iso_path)
    try:
        return [(p, sector, size) for p, _, sector, size in img.files()]
    finally:
        img.file.close()


def unpack_toolkit(iso_path, iso, folder):
    """Disc Toolkit layout: layer0/<file> plus disc_manifest.tsv FILE rows."""
    os.makedirs(os.path.join(folder, 'layer0'))
    rows = ['TOTAL_SECTORS\t%d\tLAYER1_START\t0' % (len(iso) // SECTOR)]
    for p, sector, size in entries(iso_path):
        with open(os.path.join(folder, 'layer0', p), 'wb') as f:
            f.write(iso[sector * SECTOR:sector * SECTOR + size])
        rows.append('FILE\t0\t%d\t%d\t/%s\tlayer0/%s' % (sector, size, p, p))
    with open(os.path.join(folder, 'disc_manifest.tsv'), 'w', newline='\n') as f:
        f.write('\n'.join(rows) + '\n')


def unpack_plain(iso_path, iso, folder):
    os.makedirs(folder)
    for p, sector, size in entries(iso_path):
        with open(os.path.join(folder, p), 'wb') as f:
            f.write(iso[sector * SECTOR:sector * SECTOR + size])


def unpack_koudelka(discs, folder):
    """Koudelka layout: one manifest, DISC rows, FILE rows per disc, the boot program shared between discs."""
    rows = []
    for num, (iso_path, iso) in enumerate(discs, 1):
        rows.append('DISC\t%d\tVOL\tX\t%d\t0\tiso_meta.bin' % (num, len(iso) // SECTOR))
        for p, sector, size in entries(iso_path):
            rel = 'disc%d/%s' % (num, p) if p == 'SYSTEM.CNF' else 'shared/%s' % p
            os.makedirs(os.path.join(folder, os.path.dirname(rel)), exist_ok=True)
            with open(os.path.join(folder, rel), 'wb') as f:
                f.write(iso[sector * SECTOR:sector * SECTOR + size])
            rows.append('FILE\t%d\t%d\t%d\t%d\tF1\t%s\t%s\tsha' % (num, sector, (size + 2047) // 2048, size, p, rel))
    with open(os.path.join(folder, 'disc_manifest.tsv'), 'w', newline='\n') as f:
        f.write('\n'.join(rows) + '\n')


def hashes(path):
    out = io.StringIO()
    failures = ra_hash.run([path], out)
    lines = [l for l in out.getvalue().splitlines() if not l.startswith('    ')]
    return failures, [l.split()[0] for l in lines], out.getvalue()


def test_parser():
    f = ra_hash.find_exe_name
    check(f(b'BOOT2 = cdrom0:\\SLUS_203.47;1\r\nVER = 1.00\r\n', b'BOOT2', b'cdrom0:') == 'SLUS_203.47', 'PS2 BOOT2 line')
    check(f(b'BOOT2=cdrom0:SLUS_213.26;1\n', b'BOOT2', b'cdrom0:') == 'SLUS_213.26', 'no spaces, no backslash')
    check(f(b'boot2 = cdrom0:\\SLUS_203.47;1\n', b'BOOT2', b'cdrom0:') is None, 'key is case sensitive (strncmp)')
    check(f(b'  BOOT2 = cdrom0:\\A.ELF;1\n', b'BOOT2', b'cdrom0:') is None, 'key only at the start of a line')
    check(f(b'BOOT2 = cdrom0:\\A.ELF;1\nBOOT = cdrom:\\SLUS_010.51;1\n', b'BOOT', b'cdrom:') == 'SLUS_010.51',
          'BOOT skips a BOOT2 line')
    check(f(b'BOOT = CDROM:\\X.EXE;1\n', b'BOOT', b'cdrom:') == 'CDROM:\\X.EXE', 'prefix is case sensitive too')
    check(f(b'BOOT = cdrom:\\DIR\\X.EXE;1\n', b'BOOT', b'cdrom:') == 'DIR\\X.EXE', 'inner backslash kept')
    check(f(b'BOOT = cdrom:\\' + b'A' * 80 + b';1\n', b'BOOT', b'cdrom:') == 'A' * 63, 'name cut at 63 chars')
    check(f(b'VER = 1\x00BOOT = cdrom:\\X.EXE\n', b'BOOT', b'cdrom:') is None, 'stops at a NUL')


def test_ps2(tmp):
    elf = b'\x7fELF' + bytes(range(256)) * 20 + b'tail'  # 5124 bytes, not a sector multiple
    prog = os.path.join(tmp, 'SLUS_203.47')
    with open(prog, 'wb') as f:
        f.write(elf)
    iso = bytes(mkiso.build(prog, []))
    iso_path = os.path.join(tmp, 'ps2.iso')
    with open(iso_path, 'wb') as f:
        f.write(iso)
    want = hashlib.md5(b'SLUS_203.47' + elf).hexdigest()

    n, got, text = hashes(iso_path)
    check(n == 0 and got == [want], 'PS2 .iso hash', text)
    unpack_toolkit(iso_path, iso, os.path.join(tmp, 'game2', 'disc1_files'))
    n, got, text = hashes(os.path.join(tmp, 'game2'))
    check(n == 0 and got == [want], 'PS2 Disc Toolkit folder, found from the game folder', text)
    unpack_plain(iso_path, iso, os.path.join(tmp, 'plain2', 'disc'))
    n, got, text = hashes(os.path.join(tmp, 'plain2'))
    check(n == 0 and got == [want], 'PS2 plain disc/ folder', text)
    check(' PS2 ' in text, 'PS2 told from SYSTEM.CNF')


def ps1_exe(text_size, tail):
    head = bytearray(SECTOR)
    head[0:8] = b'PS-X EXE'
    struct.pack_into('<I', head, 28, text_size)
    return bytes(head) + bytes((i * 7) & 255 for i in range(text_size)) + tail


def test_ps1(tmp):
    cnf = b'BOOT = cdrom:\\%s;1\r\nTCB = 4\r\nEVENT = 10\r\nSTACK = 801FFFF0\r\n'
    discs, wants = [], []
    for num, serial in enumerate(['SLUS_010.51', 'SLUS_011.00'], 1):
        exe = ps1_exe(4096, b'padding after the program that RA leaves out')
        prog = os.path.join(tmp, serial)
        with open(prog, 'wb') as f:
            f.write(exe)
        iso = bytes(mkiso.build(prog, [], cnf=cnf))
        iso_path = os.path.join(tmp, 'ps1_%d.iso' % num)
        with open(iso_path, 'wb') as f:
            f.write(iso)
        discs.append((iso_path, iso))
        wants.append(hashlib.md5(serial.encode() + exe[:SECTOR + 4096]).hexdigest())
        os.remove(prog)

    bin_path = os.path.join(tmp, 'ps1_1.bin')
    with open(bin_path, 'wb') as f:
        f.write(to_raw_mode2(discs[0][1]))
    with open(os.path.join(tmp, 'ps1_1.cue'), 'w') as f:
        f.write('FILE "ps1_1.bin" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n')
    n, got, text = hashes(bin_path)
    check(n == 0 and got == [wants[0]], 'PS1 .bin hash (header size + 2048, tail left out)', text)
    n, got, text = hashes(os.path.join(tmp, 'ps1_1.cue'))
    check(n == 0 and got == [wants[0]], 'PS1 .cue hash', text)
    check(' PS1 ' in text, 'PS1 told from SYSTEM.CNF')

    kou = os.path.join(tmp, 'koudelka')
    unpack_koudelka(discs, os.path.join(kou, 'disc_files'))
    n, got, text = hashes(kou)
    check(n == 0 and got == wants, 'Koudelka manifest: one hash per disc, in disc order', text)
    check(wants[0] != wants[1], 'same program, different boot name, different hash')


def test_ps1_short(tmp):
    """A header that asks for more than the file holds: the image reads on into the next sectors like RA does, a
    folder cannot, so it says so instead of printing a wrong hash."""
    exe = ps1_exe(4096, b'')[:SECTOR + 1000]
    prog = os.path.join(tmp, 'SLUS_999.99')
    with open(prog, 'wb') as f:
        f.write(exe)
    iso = bytes(mkiso.build(prog, [], cnf=b'BOOT = cdrom:\\%s;1\r\n'))
    iso_path = os.path.join(tmp, 'short.iso')
    with open(iso_path, 'wb') as f:
        f.write(iso)
    exe_sector = [s for p, s, _ in entries(iso_path) if p == 'SLUS_999.99'][0]
    want = hashlib.md5(b'SLUS_999.99' + iso[exe_sector * SECTOR:exe_sector * SECTOR + SECTOR + 4096]).hexdigest()
    n, got, text = hashes(iso_path)
    check(n == 0 and got == [want], 'short PS1 exe, from the image: reads past the file', text)
    unpack_plain(iso_path, iso, os.path.join(tmp, 'short'))
    n, _, text = hashes(os.path.join(tmp, 'short'))
    check(n == 1 and 'only' in text, 'short PS1 exe, from a folder: refuses', text)


def test_psx_exe_fallback(tmp):
    folder = os.path.join(tmp, 'psxexe')
    os.makedirs(folder)
    exe = ps1_exe(2048, b'')
    with open(os.path.join(folder, 'PSX.EXE'), 'wb') as f:
        f.write(exe)
    n, got, text = hashes(folder)
    check(n == 0 and got == [hashlib.md5(b'PSX.EXE' + exe).hexdigest()], 'PSX.EXE without SYSTEM.CNF', text)


def test_errors(tmp):
    folder = os.path.join(tmp, 'empty')
    os.makedirs(folder)
    n, _, text = hashes(folder)
    check(n == 1 and 'no disc_manifest' in text, 'empty folder is reported', text)
    evil = os.path.join(tmp, 'evil')
    os.makedirs(evil)
    with open(os.path.join(evil, 'disc_manifest.tsv'), 'w') as f:
        f.write('FILE\t0\t20\t10\t/SYSTEM.CNF\t../../outside.txt\n')
    n, _, text = hashes(evil)
    check(n == 1 and 'leaves the disc folder' in text, 'manifest path traversal refused', text)


def main():
    tmp = tempfile.mkdtemp(prefix='ra_hash_test_')
    try:
        test_parser()
        test_ps2(tmp)
        test_ps1(tmp)
        test_ps1_short(tmp)
        test_psx_exe_fallback(tmp)
        test_errors(tmp)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    if FAILS:
        print('[FAIL] %d check(s) failed' % len(FAILS))
        sys.exit(1)
    print('[PASS] ra_hash_test')


if __name__ == '__main__':
    main()

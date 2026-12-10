# Written by NFG.
"""Print the RetroAchievements hash of each disc of an installed game, to compare with the game's hash list on RA.

RA identifies a PS1 or PS2 disc by MD5 of the boot program's name followed by the program itself (rcheevos, MIT,
src/rhash/hash_disc.c: rc_hash_find_playstation_executable, rc_hash_psx, rc_hash_ps2, rc_hash_cd_file). This file
follows that code step by step, so the hash comes out the same from our unpacked disc folders as from the image.

Accepts, in any mix:
  - a game folder (games/koudelka, games/sh2-covenant, ...): every disc_manifest.tsv one level down is used
  - a disc folder holding disc_manifest.tsv (PS2 Disc Toolkit format, or Koudelka's 4-disc format)
  - a plain folder holding SYSTEM.CNF and the boot program
  - a disc image: .iso (2048-byte sectors), .bin or .cue (2352-byte sectors)
With no arguments, every folder under games/ is checked.

Reads only. Nothing is written or sent anywhere.
"""
import argparse
import hashlib
import os
import struct
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.dirname(SCRIPT_DIR)
sys.path.insert(0, SCRIPT_DIR)
import disc  # noqa: E402

SECTOR = 2048
RAW_SECTOR = 2352
SYNC = b'\x00' + b'\xff' * 10 + b'\x00'
MAX_BUFFER_SIZE = 64 * 1024 * 1024  # rc_hash_internal.h
EXE_NAME_SIZE = 64                  # char exe_name[64] in rc_hash_psx / rc_hash_ps2
SPACE = b' \t\n\v\f\r'              # C isspace() in the "C" locale


class Problem(Exception):
    pass


def norm(path):
    """An ISO 9660 path as one key: forward slashes, no leading slash, no ;1 version, upper case (rc_cd_find_file_sector
    compares names with strncasecmp)."""
    path = path.replace('\\', '/').strip('/')
    parts = [p.split(';')[0] for p in path.split('/') if p]
    return '/'.join(parts).upper()


def find_exe_name(cnf_sector, key, prefix):
    """rc_hash_find_playstation_executable on the first sector of SYSTEM.CNF. Returns the name, or None."""
    buf = cnf_sector[:SECTOR - 1]
    nul = buf.find(b'\x00')
    if nul >= 0:
        buf = buf[:nul]
    i, end = 0, len(buf)
    while i < end:
        if buf.startswith(key, i):  # strncmp: case matters, and only at the start of a line
            p = i + len(key)
            while p < end and buf[p] in SPACE:
                p += 1
            if p < end and buf[p] == ord('='):
                p += 1
                while p < end and buf[p] in SPACE:
                    p += 1
                if buf.startswith(prefix, p):
                    p += len(prefix)
                while p < end and buf[p] == ord('\\'):
                    p += 1
                start = p
                while p < end and buf[p] not in SPACE and buf[p] != ord(';'):
                    p += 1
                return buf[start:min(p, start + EXE_NAME_SIZE - 1)].decode('latin-1')
            i = p
        while i < end and buf[i] != ord('\n'):
            i += 1
        i += 1
    return None


class Disc:
    """One disc's files. Subclasses give lookup(path) -> handle or None, size(handle), and read(handle, n): the first n
    bytes starting at the file's first sector. On an image n may run past the file into the sectors that follow, as it
    does in rc_hash_cd_file; on a folder it cannot, and read() returns what there is."""
    label = ''

    def cnf_sector(self):
        h = self.lookup('SYSTEM.CNF')
        if h is None:
            return None
        data = self.read(h, SECTOR)
        return data + bytes(SECTOR - len(data))  # a folder holds the file only; on disc the rest of the sector is zeros


def ra_hash(d, platform):
    """Returns (hash, exe_name, hashed_bytes, notes)."""
    notes = []
    cnf = d.cnf_sector()
    name, handle = None, None
    if cnf is not None:
        key, prefix = (b'BOOT', b'cdrom:') if platform == 'ps1' else (b'BOOT2', b'cdrom0:')
        name = find_exe_name(cnf, key, prefix)
        if name is not None:
            handle = d.lookup(name)
    if handle is None and platform == 'ps1':
        handle = d.lookup('PSX.EXE')
        if handle is not None:
            name = 'PSX.EXE'
    if handle is None:
        raise Problem('no boot program found (SYSTEM.CNF %s)' % ('missing' if cnf is None else 'names %r' % name))

    size = d.size(handle)
    head = d.read(handle, 32)
    if platform == 'ps1':
        if head[:7] == b'PS-X EX':
            size = struct.unpack_from('<I', head, 28)[0] + SECTOR
        else:
            notes.append('%s has no PS-X EXE header, hashed at its directory size like RA does' % name)
    elif head[:4] != b'\x7fELF':
        notes.append('%s is not an ELF, hashed anyway like RA does' % name)
    size = min(size, MAX_BUFFER_SIZE)
    data = d.read(handle, size)
    if len(data) < size:
        raise Problem('%s: RA hashes %d bytes, only %d are here (the header asks for more than the file holds, '
                      'so RA reads on into the next sectors; hash the original image instead)' % (name, size, len(data)))
    md5 = hashlib.md5()
    md5.update(name.encode('latin-1'))
    md5.update(data)
    return md5.hexdigest(), name, size, notes


class ImageDisc(Disc):
    def __init__(self, path):
        self.label = path
        with disc.open_source(path) as f:
            first = f.read(RAW_SECTOR)
        self.raw = path.lower().endswith('.cue') or (len(first) == RAW_SECTOR and first[:12] == SYNC)
        self.image = RawImage(path) if self.raw else disc.Image(path)
        self.entries = {}
        for p, layer, sector, size in self.image.files():
            if layer.index == 0:  # RA reads the first track, which on a dual layer DVD is layer 0's file system
                self.entries.setdefault(norm(p), (sector, size))

    def lookup(self, path):
        return self.entries.get(norm(path))

    def size(self, h):
        return h[1]

    def read(self, h, n):
        return self.image.read(h[0], (n + SECTOR - 1) // SECTOR)[:n]


class RawImage(disc.Image):
    """disc.Image over a 2352-byte sector CD: every read returns the 2048 data bytes of each sector (Mode 1 at byte 16,
    Mode 2 Form 1 at byte 24, after the subheader)."""

    def __init__(self, path):
        self.path = path
        self.file = disc.open_source(path)
        self.file.seek(0, os.SEEK_END)
        self.size = self.file.tell() // RAW_SECTOR * SECTOR
        self.layers = [disc.Layer(0, 0, self.pvd(16))]

    def read(self, sector, count):
        out = bytearray()
        self.file.seek(sector * RAW_SECTOR)
        for _ in range(count):
            raw = self.file.read(RAW_SECTOR)
            if len(raw) < RAW_SECTOR:
                break
            start = 16 if raw[15] == 1 else 24
            out += raw[start:start + SECTOR]
        return bytes(out)


class FileDisc(Disc):
    """Files on disk, keyed by ISO path. Each value is (local file, directory size) or (None, size, fill byte)."""

    def __init__(self, label, files):
        self.label = label
        self.files = files

    def lookup(self, path):
        return self.files.get(norm(path))

    def size(self, h):
        return h[1]

    def read(self, h, n):
        if h[0] is None:
            return bytes([h[2]]) * min(n, h[1])
        with open(h[0], 'rb') as f:
            return f.read(n)


def read_manifest(path):
    rows = []
    with open(path, 'r', encoding='utf-8', errors='replace') as f:
        for line in f:
            line = line.rstrip('\r\n')
            if line and not line.startswith('#'):
                rows.append(line.split('\t'))
    return rows


def safe_join(base, rel):
    target = os.path.realpath(os.path.join(base, rel.replace('/', os.sep)))
    if os.path.commonpath([os.path.realpath(base), target]) != os.path.realpath(base):
        raise Problem('manifest path leaves the disc folder: %r' % rel)
    return target


def manifest_discs(folder):
    """The discs one disc_manifest.tsv describes, with the platform of each."""
    rows = read_manifest(os.path.join(folder, 'disc_manifest.tsv'))
    if any(r[0] == 'DISC' for r in rows):  # Koudelka: FILE <disc> <lba> <sectors> <size> <F1|RAW2352> <iso> <local> <sha>
        per = {}
        for r in rows:
            if r[0] == 'DISC' and len(r) >= 2:
                per.setdefault(r[1], {})
            elif r[0] == 'FILE' and len(r) >= 8 and r[5] == 'F1':
                per.setdefault(r[1], {})[norm(r[6])] = (safe_join(folder, r[7]), int(r[4]))
            elif r[0] == 'FILL' and len(r) >= 8:
                per.setdefault(r[1], {})[norm(r[6])] = (None, int(r[4]), int(r[7], 16))
        return [(FileDisc('%s, disc %s' % (folder, n), per[n]), 'ps1') for n in sorted(per, key=int)]
    files = {}  # Disc Toolkit: FILE <layer> <sector> <size> <iso path> <local path>
    for r in rows:
        if r[0] == 'FILE' and len(r) >= 6 and not r[5].startswith('@'):
            files[norm(r[4])] = (safe_join(folder, r[5]), int(r[3]))
    return [(FileDisc(folder, files), None)]


def plain_disc(folder):
    files = {}
    for root, _, names in os.walk(folder):
        for name in names:
            full = os.path.join(root, name)
            files[norm(os.path.relpath(full, folder))] = (full, os.path.getsize(full))
    return FileDisc(folder, files)


def guess_platform(d):
    """PS2 when SYSTEM.CNF has a BOOT2 line, PS1 when it has BOOT (or there is a PSX.EXE)."""
    cnf = d.cnf_sector()
    if cnf is not None:
        if find_exe_name(cnf, b'BOOT2', b'cdrom0:') is not None:
            return 'ps2'
        if find_exe_name(cnf, b'BOOT', b'cdrom:') is not None:
            return 'ps1'
    return 'ps1' if d.lookup('PSX.EXE') is not None else None


def discs_for(path):
    if os.path.isfile(path):
        return [(ImageDisc(path), None)]
    if not os.path.isdir(path):
        raise Problem('not found')
    if os.path.isfile(os.path.join(path, 'disc_manifest.tsv')):
        return manifest_discs(path)
    found = []
    for sub in sorted(os.listdir(path)):
        if os.path.isfile(os.path.join(path, sub, 'disc_manifest.tsv')):
            found += manifest_discs(os.path.join(path, sub))
    if found:
        return found
    if plain_root(path):
        return [(plain_disc(path), None)]
    found = [(plain_disc(os.path.join(path, sub)), None) for sub in sorted(os.listdir(path))
             if plain_root(os.path.join(path, sub))]  # e.g. games/<game>/disc, the files the PS2 builders extract
    if found:
        return found
    raise Problem('no disc_manifest.tsv, SYSTEM.CNF or disc image here')


def plain_root(folder):
    return any(os.path.isfile(os.path.join(folder, n)) for n in ('SYSTEM.CNF', 'PSX.EXE'))


def has_disc(folder):
    """True when discs_for() would find something in the folder (used to skip non-game folders under games/)."""
    def holds(p):
        return os.path.isfile(os.path.join(p, 'disc_manifest.tsv')) or plain_root(p)
    return holds(folder) or any(holds(os.path.join(folder, s)) for s in os.listdir(folder))


def run(paths, out):
    failures = 0
    for path in paths:
        try:
            discs = discs_for(path)
        except (Problem, OSError, SystemExit) as e:  # disc.Image stops with sys.exit on a damaged image
            print('%s: %s' % (path, e), file=out)
            failures += 1
            continue
        for d, platform in discs:
            try:
                platform = platform or guess_platform(d)
                if platform is None:
                    raise Problem('cannot tell PS1 from PS2: SYSTEM.CNF has no BOOT or BOOT2 line')
                digest, name, size, notes = ra_hash(d, platform)
            except (Problem, OSError, ValueError) as e:
                print('%s: %s' % (d.label, e), file=out)
                failures += 1
                continue
            print('%s  %s  %s (%d bytes)  %s' % (digest, platform.upper(), name, size, d.label), file=out)
            for note in notes:
                print('    note: ' + note, file=out)
    return failures


def main():
    sys.stdout.reconfigure(newline='\n')
    parser = argparse.ArgumentParser(description='Print the RetroAchievements hash of installed discs or disc images.')
    parser.add_argument('paths', nargs='*', help='game folders, disc folders or images (default: every folder in games/)')
    args = parser.parse_args()
    paths = args.paths
    if not paths:
        games = os.path.join(REPO_ROOT, 'games')
        paths = [p for p in (os.path.join(games, g) for g in sorted(os.listdir(games)))
                 if os.path.isdir(p) and has_disc(p)] if os.path.isdir(games) else []
        if not paths:
            parser.error('no games/ folder here: name the game folders or disc images to hash')
    sys.exit(1 if run(paths, sys.stdout) else 0)


if __name__ == '__main__':
    main()

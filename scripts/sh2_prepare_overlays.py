#!/usr/bin/env python3
# Written by NFG.
"""Extract SLUS_210.41 and all three MWo3 code overlays (OPENING.BIN, FIELD.BIN,
BATTLE.BIN) cleanly from Shadow Hearts: Covenant Disc 1 ISO, build deterministic
0x0045C000-based overlay images, and seed entries.txt with all static constructors.
"""
import binascii
import os
import re
import struct
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, SCRIPT_DIR)
import disc  # noqa: E402

WINDOW_BASE = 0x0045C000
WINDOW_UNIT = 0x4000
OVERLAY_FILES = ("OPENING.BIN", "FIELD.BIN", "BATTLE.BIN")
MANAGED_RE = re.compile(r"^([0-9A-Fa-f]{8})_[0-9A-Fa-f]{8}\.bin$")


def is_unpacked_disc(path: str | None) -> bool:
    return bool(path and os.path.isdir(path) and os.path.isfile(os.path.join(path, "disc_manifest.tsv")))


def _norm_iso_name(name: str) -> str:
    n = name.replace("\\", "/").lstrip("/")
    if ";" in n:
        n = n.split(";", 1)[0]
    return n.upper()


def read_iso_file(img: disc.Image, name: str) -> bytes:
    entry = img.find(name)
    if not entry:
        raise RuntimeError(f"{name} not found in {img.path}")
    _, _, sector, size = entry
    img.file.seek(sector * disc.SECTOR)
    data = img.file.read(size)
    if len(data) != size:
        raise RuntimeError(f"Short read for {name}: got {len(data)} of {size} bytes")
    return data


def read_unpacked_file(folder: str, name: str) -> bytes:
    target = _norm_iso_name(name)
    manifest_path = os.path.join(folder, "disc_manifest.tsv")
    fallback_rel: str | None = None
    with open(manifest_path, "r", encoding="utf-8") as mf:
        for raw_line in mf:
            line = raw_line.rstrip("\r\n")
            if not line or line.startswith("#"):
                continue
            parts = line.split("\t")
            if len(parts) >= 6 and parts[0] == "FILE":
                layer = parts[1]
                iso_rel = _norm_iso_name(parts[4])
                local_rel = parts[5]
                if iso_rel == target:
                    if layer == "0":
                        with open(os.path.join(folder, local_rel), "rb") as f:
                            return f.read()
                    if fallback_rel is None:
                        fallback_rel = local_rel
    if fallback_rel is not None:
        with open(os.path.join(folder, fallback_rel), "rb") as f:
            return f.read()
    # Direct fallback scan inside layer0/
    layer0 = os.path.join(folder, "layer0")
    if os.path.isdir(layer0):
        for fn in os.listdir(layer0):
            if _norm_iso_name(fn) == target:
                with open(os.path.join(layer0, fn), "rb") as f:
                    return f.read()
    raise RuntimeError(f"{name} not found in unpacked disc folder {folder}")


def read_pvd_disc_marker(disc_path: str) -> str:
    if is_unpacked_disc(disc_path):
        manifest_path = os.path.join(disc_path, "disc_manifest.tsv")
        meta_path = os.path.join(disc_path, "disc_meta.bin")
        with open(manifest_path, "r", encoding="utf-8") as mf:
            for raw_line in mf:
                line = raw_line.rstrip("\r\n")
                if not line or line.startswith("#"):
                    continue
                parts = line.split("\t")
                if len(parts) >= 4 and parts[0] == "META":
                    start_sec = int(parts[1])
                    count_sec = int(parts[2])
                    meta_off = int(parts[3])
                    if start_sec <= 16 < start_sec + count_sec:
                        with open(meta_path, "rb") as f:
                            f.seek(meta_off + (16 - start_sec) * disc.SECTOR + 190)
                            raw = f.read(16)
                        return raw.split(b"\x00", 1)[0].decode("ascii", "replace").strip()
        return ""
    with open(disc_path, "rb") as f:
        for ss, uo in ((disc.SECTOR, 0), (2352, 24), (2352, 16)):
            f.seek(16 * ss + uo)
            sec = f.read(2048)
            if len(sec) == 2048 and sec[:6] == b"\x01CD001":
                return sec[190:206].split(b"\x00", 1)[0].decode("ascii", "replace").strip()
        f.seek(16 * disc.SECTOR + 190)
        raw = f.read(16)
    return raw.split(b"\x00", 1)[0].decode("ascii", "replace").strip()


SH2_DISC1_SERIALS = {"SLUS_210.41", "SLES_820.30", "SLPS_253.34", "SLPS_732.14", "SLPM_732.14", "SLPM_658.88"}
SH2_DISC2_SERIALS = {"SLUS_210.44", "SLES_820.31", "SLPS_253.35", "SLPS_732.15", "SLPM_732.15"}
SH2_SAME_SERIAL_MULTI_DISC = {"SLPS_732.14", "SLPM_732.14", "SLPM_658.88"}

def is_disc2_filename(path_or_name: str) -> bool:
    """Return True if filename indicates Disc 2 / Disc B (ignoring Disc 1 / Disc A)."""
    base = os.path.basename(path_or_name.rstrip("\\/")).lower()
    stem, ext = os.path.splitext(base)
    if ext not in (".iso", ".chd", ".cso", ".bin", ".cue"):
        stem = base
    tokens = [t for t in re.split(r"[^a-z0-9]+", stem) if t]
    for i, tok in enumerate(tokens):
        if tok in ("disc2", "disk2", "cd2", "discb", "diskb", "cdb", "d2"):
            return True
        if tok in ("disc1", "disk1", "cd1", "disca", "diska", "cda", "d1"):
            return False
        if tok in ("disc", "disk", "cd") and i + 1 < len(tokens):
            nxt = tokens[i + 1]
            if nxt in ("2", "b"):
                return True
            if nxt in ("1", "a"):
                return False
    if any(tag in base for tag in ("(2)", "(b)", "[2]", "[b]")):
        return True
    if any(tag in base for tag in ("(1)", "(a)", "[1]", "[a]")):
        return False
    for i, tok in enumerate(tokens):
        if tok == "b" and (i == 0 or tokens[i - 1] not in ("rev", "ver", "r", "v")):
            return True
    if tokens and tokens[-1] == "2" and len(tokens) >= 2 and tokens[-2] not in ("hearts", "sh", "ver", "rev", "v"):
        if re.search(r"[_-]2(?:\.[^.]+)?$", base):
            return True
    return False


def _disc_layout_fingerprint(disc_path: str) -> tuple[int, int]:
    """Return (total_sectors, total_file_bytes) for distinguishing rebuilt same-serial discs."""
    if is_unpacked_disc(disc_path):
        total_sectors = 0
        total_bytes = 0
        manifest_path = os.path.join(disc_path, "disc_manifest.tsv")
        try:
            with open(manifest_path, "r", encoding="utf-8") as mf:
                for raw_line in mf:
                    line = raw_line.rstrip("\r\n")
                    if not line or line.startswith("#"):
                        continue
                    parts = line.split("\t")
                    if parts[0] == "TOTAL_SECTORS" and len(parts) >= 2:
                        try:
                            total_sectors = int(parts[1])
                        except ValueError:
                            pass
                    elif parts[0] == "FILE" and len(parts) >= 6:
                        try:
                            sz = int(parts[3])
                        except ValueError:
                            sz = 0
                        if sz <= 0:
                            local_path = os.path.join(disc_path, parts[5])
                            if os.path.isfile(local_path):
                                sz = os.path.getsize(local_path)
                        total_bytes += sz
        except OSError:
            pass
        return total_sectors, total_bytes
    try:
        sz = os.path.getsize(disc_path)
        return sz // disc.SECTOR, sz
    except OSError:
        return 0, 0


def detect_disc_number(disc_path: str, boot_name: str | None = None) -> int:
    """Return 1 or 2 for a Shadow Hearts: Covenant disc image or unpacked disc folder."""
    boot = (boot_name or detect_boot_name(disc_path)).upper()
    if boot in SH2_DISC2_SERIALS:
        return 2
    if boot in SH2_SAME_SERIAL_MULTI_DISC:
        try:
            mk = read_pvd_disc_marker(disc_path)
            if mk == "1":
                return 2
            if mk == "0":
                return 1
        except Exception:
            pass
        if is_disc2_filename(os.path.abspath(disc_path)):
            return 2
    return 1


def find_main_elf_ctors(elf: bytes, boot_name: str = "SLUS_210.41") -> list[int]:
    """Read Metrowerks __init_start..__init_end constructor table from SH2 boot ELF."""
    phoff, = struct.unpack_from("<I", elf, 28)
    phentsize, phnum = struct.unpack_from("<HH", elf, 42)
    segs = []
    for i in range(phnum):
        p_type, p_off, p_vaddr, _, p_filesz, p_memsz, p_flags, _ = struct.unpack_from("<8I", elf, phoff + i * phentsize)
        if p_type == 1 and p_filesz > 0:
            segs.append((p_vaddr, p_off, p_filesz, p_flags))

    def read_vaddr(addr: int, n: int) -> bytes | None:
        for vaddr, off, fsz, _ in segs:
            if vaddr <= addr and addr + n <= vaddr + fsz:
                return elf[off + (addr - vaddr): off + (addr - vaddr) + n]
        return None

    if boot_name.upper() == "SLUS_210.41":
        # Standard NTSC-U SLUS_210.41 (CRC F3BDB2E6) static constructor table: 0x00438010..0x00438098
        known_ntsc_u = [
            0x437300, 0x437310, 0x437360, 0x4373B0, 0x4373F0, 0x437410, 0x437450, 0x437480,
            0x4374C0, 0x437500, 0x437530, 0x4375A0, 0x437610, 0x4376C0, 0x437710, 0x437780,
            0x4377D0, 0x437820, 0x437870, 0x4378C0, 0x437900, 0x437990, 0x4379F0, 0x437A40,
            0x437AC0, 0x437B10, 0x437B60, 0x437BB0, 0x437C00, 0x437C80, 0x437CE0, 0x437D50,
            0x437DC0, 0x437E10,
        ]
        out = []
        for addr in known_ntsc_u:
            b = read_vaddr(addr, 4)
            if b and struct.unpack("<I", b)[0] != 0:
                out.append(addr)
        return out

    # For PAL (SLES_820.30) or patched ELFs: read .ctors/.init_array sections if section headers exist.
    shoff, = struct.unpack_from("<I", elf, 32)
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", elf, 46)
    out: list[int] = []
    if shoff and shnum and shstrndx < shnum and shoff + shnum * shentsize <= len(elf):
        shstr_off = struct.unpack_from("<I", elf, shoff + shstrndx * shentsize + 16)[0]
        shstr_sz = struct.unpack_from("<I", elf, shoff + shstrndx * shentsize + 20)[0]
        shstr = elf[shstr_off: shstr_off + shstr_sz]
        for i in range(shnum):
            s_name, _, _, _, s_off, s_sz = struct.unpack_from("<6I", elf, shoff + i * shentsize)
            end = shstr.find(b"\x00", s_name)
            name = shstr[s_name: end if end >= 0 else s_name].decode("ascii", "replace")
            if name in (".ctors", ".init_array", ".init") and s_sz >= 4 and s_off + s_sz <= len(elf):
                for off in range(0, s_sz, 4):
                    fn = struct.unpack_from("<I", elf, s_off + off)[0]
                    if fn and (fn & 3) == 0 and read_vaddr(fn, 4) is not None:
                        out.append(fn)
    return out


def detect_boot_name(disc_path: str) -> str:
    if is_unpacked_disc(disc_path):
        sys_cnf = read_unpacked_file(disc_path, "SYSTEM.CNF")
    else:
        img = disc.Image(disc_path)
        sys_cnf = read_iso_file(img, "SYSTEM.CNF")
    m = re.search(rb"BOOT2\s*=\s*cdrom0:[\\/]*([^;\s]+)", sys_cnf, re.IGNORECASE)
    if not m:
        raise RuntimeError(f"Could not parse BOOT2 executable from SYSTEM.CNF in {disc_path}")
    return m.group(1).decode("ascii").upper()


def prepare(game_dir: str, disc1_path: str, disc2_path: str | None = None) -> None:
    disc_out = os.path.join(game_dir, "disc")
    overlays_dir = os.path.join(game_dir, "overlays")
    entries_path = os.path.join(game_dir, "entries.txt")
    os.makedirs(disc_out, exist_ok=True)
    os.makedirs(overlays_dir, exist_ok=True)

    if is_unpacked_disc(disc1_path):
        read_file = lambda name: read_unpacked_file(disc1_path, name)
    else:
        img = disc.Image(disc1_path)
        read_file = lambda name: read_iso_file(img, name)

    sys_cnf = read_file("SYSTEM.CNF")
    with open(os.path.join(disc_out, "SYSTEM.CNF"), "wb") as f:
        f.write(sys_cnf)

    m = re.search(rb"BOOT2\s*=\s*cdrom0:[\\/]*([^;\s]+)", sys_cnf, re.IGNORECASE)
    if not m:
        raise RuntimeError("Could not parse BOOT2 executable from SYSTEM.CNF")
    boot_name = m.group(1).decode("ascii").upper()
    if detect_disc_number(disc1_path, boot_name) == 2:
        raise RuntimeError(
            f"Disc 2 ({boot_name}) was provided as Disc 1! Please provide Shadow Hearts: Covenant Disc 1 (SLUS_210.41, SLES_820.30, or SLPS_732.14) first."
        )
    if boot_name not in SH2_DISC1_SERIALS:
        print(f"[prepare] [warn] Non-standard SH2 Disc 1 serial ({boot_name}); proceeding in fan-translation/custom mode.")
    elf_bytes = read_file(boot_name)
    elf_path = os.path.join(disc_out, boot_name)
    with open(elf_path, "wb") as f:
        f.write(elf_bytes)
    print(f"[prepare] Extracted {boot_name} ({len(elf_bytes):,} bytes)")

    if disc2_path and (os.path.isfile(disc2_path) or is_unpacked_disc(disc2_path)):
        boot2 = detect_boot_name(disc2_path)
        if detect_disc_number(disc2_path, boot2) == 1 and (
            boot2 in SH2_DISC1_SERIALS or boot2 in SH2_SAME_SERIAL_MULTI_DISC
        ):
            accepted_rebuilt_d2 = False
            if boot2 in SH2_SAME_SERIAL_MULTI_DISC:
                same_path = os.path.abspath(disc1_path).lower() == os.path.abspath(disc2_path).lower()
                fp1 = _disc_layout_fingerprint(disc1_path)
                fp2 = _disc_layout_fingerprint(disc2_path)
                if not same_path and fp1 != fp2 and (fp1 != (0, 0) or fp2 != (0, 0)):
                    print(
                        f"[prepare] [warn] Same-serial multi-disc ({boot2}) has matching/missing PVD marker, "
                        f"but Disc 1 and Disc 2 layouts differ ({fp1} vs {fp2}); accepting Disc 2 (rebuilt/fan-translation ISO mode)."
                    )
                    accepted_rebuilt_d2 = True
            if not accepted_rebuilt_d2:
                raise RuntimeError(
                    f"Disc 1 ({boot2}) was provided as Disc 2! Please supply Shadow Hearts: Covenant Disc 2 (SLUS_210.44, SLES_820.31, or SLPS_732.14 Disc 2)."
                )
        if boot2 not in SH2_DISC2_SERIALS and boot2 not in SH2_SAME_SERIAL_MULTI_DISC:
            print(f"[prepare] [warn] Non-standard SH2 Disc 2 serial ({boot2}); proceeding in fan-translation/custom mode.")
        marker1 = read_pvd_disc_marker(disc1_path)
        marker2 = read_pvd_disc_marker(disc2_path)
        print(f"[prepare] Multi-disc verified: Disc 1 ({boot_name}, marker={marker1!r}), Disc 2 ({boot2}, marker={marker2!r})")

    # Remove old managed overlays so no stale/duplicate RAM captures remain
    for fn in os.listdir(overlays_dir):
        if MANAGED_RE.match(fn):
            os.remove(os.path.join(overlays_dir, fn))

    overlay_entries: list[str] = []
    overlay_names: set[str] = set()

    # Load all MWo3 overlays first so we can derive window_base dynamically for NTSC-U, PAL, or patched ELFs
    parsed_overlays: list[tuple[str, bytes, int, int, int, int]] = []
    for ov_name in OVERLAY_FILES:
        raw = read_file(ov_name)
        magic, ov_id, vaddr, text_sz, data_sz, bss_sz, init_s, init_e = struct.unpack_from("<8I", raw, 0)
        if magic != 0x336F574D:
            raise RuntimeError(f"{ov_name}: expected MWo3 header, got 0x{magic:08X}")
        parsed_overlays.append((ov_name, raw, vaddr, text_sz, init_s, init_e))

    window_base = min(item[2] for item in parsed_overlays) & ~(WINDOW_UNIT - 1)
    if window_base != WINDOW_BASE:
        print(f"[prepare] Dynamic overlay window base: 0x{window_base:08X} (NTSC-U default is 0x{WINDOW_BASE:08X})")

    def _emit_mwo3_overlay(ov_name: str, raw: bytes, vaddr: int, text_sz: int, init_s: int, init_e: int) -> str:
        pad_head = vaddr - window_base
        total = ((pad_head + len(raw) + WINDOW_UNIT - 1) // WINDOW_UNIT) * WINDOW_UNIT
        blob = bytearray(total)
        blob[pad_head: pad_head + len(raw)] = raw
        crc = binascii.crc32(blob) & 0xFFFFFFFF
        tag = f"{window_base:08X}_{crc:08X}"
        if tag in overlay_names:
            return tag
        overlay_names.add(tag)
        out_path = os.path.join(overlays_dir, f"{tag}.bin")
        with open(out_path, "wb") as f:
            f.write(blob)

        # Seed first function after MWo3 header + all .init ctors
        first_fn = None
        for off in range(0x40, min(0x200, len(raw)), 4):
            w = struct.unpack_from("<I", raw, off)[0]
            if (w >> 16) == 0x27BD:
                first_fn = vaddr + off
                break
        if first_fn:
            overlay_entries.append(f"{tag}:{first_fn - window_base:x}")

        ctors = []
        if init_e > init_s:
            for a in range(init_s, init_e, 4):
                off = a - vaddr
                if 0 <= off <= len(raw) - 4:
                    fn = struct.unpack_from("<I", raw, off)[0]
                    if vaddr <= fn < vaddr + len(raw):
                        ctors.append(fn)
                        overlay_entries.append(f"{tag}:{fn - window_base:x}")

        print(f"[prepare] {ov_name:11s} -> {tag}.bin ({len(blob) // 1024:4d} KiB, .text={text_sz // 1024:4d} KiB, ctors={len(ctors)})")
        return tag

    for ov_name, raw, vaddr, text_sz, init_s, init_e in parsed_overlays:
        _emit_mwo3_overlay(ov_name, raw, vaddr, text_sz, init_s, init_e)

    # Dual-CRC FIELD.BIN support: if dc_pack/FIELD_dc.bin exists, emit its overlay alongside vanilla FIELD.BIN
    # so game.dll handles both vanilla and Director's Cut overlays with instant runtime switching.
    dc_field_path = os.path.join(game_dir, "dc_pack", "FIELD_dc.bin")
    if os.path.isfile(dc_field_path):
        with open(dc_field_path, "rb") as dff:
            dc_raw = dff.read()
        if len(dc_raw) >= 32:
            d_magic, _, d_vaddr, d_text_sz, _, _, d_init_s, d_init_e = struct.unpack_from("<8I", dc_raw, 0)
            if d_magic == 0x336F574D and d_vaddr >= window_base:
                _emit_mwo3_overlay("FIELD_dc", dc_raw, d_vaddr, d_text_sz, d_init_s, d_init_e)

    # Seed main-ELF static ctors + preserve any previously discovered main-ELF & overlay entry tokens
    main_entries: set[int] = set(find_main_elf_ctors(elf_bytes, boot_name=boot_name))
    other_lines: list[str] = []
    if os.path.isfile(entries_path):
        for tok in open(entries_path, "r", encoding="utf-8", errors="ignore").read().split():
            if ":" in tok:
                name, _, off_s = tok.rpartition(":")
                if name in overlay_names:
                    other_lines.append(f"{name}:{int(off_s, 16):x}")
            else:
                try:
                    main_entries.add(int(tok, 16))
                except ValueError:
                    pass

    all_tokens = [f"{a:x}" for a in sorted(main_entries)]
    seen = set(all_tokens)
    for tok in overlay_entries + other_lines:
        if tok not in seen:
            seen.add(tok)
            all_tokens.append(tok)

    with open(entries_path, "w", encoding="utf-8", newline="\n") as f:
        for tok in all_tokens:
            f.write(tok + "\n")
    print(f"[prepare] Wrote {len(all_tokens)} entry seeds to entries.txt ({len(main_entries)} main, {len(all_tokens) - len(main_entries)} overlay)")
    return boot_name


def main() -> None:
    if len(sys.argv) < 3:
        sys.exit("usage: sh2_prepare_overlays.py <game_dir> <disc1.iso> [disc2.iso]")
    prepare(sys.argv[1], sys.argv[2], sys.argv[3] if len(sys.argv) > 3 else None)


if __name__ == "__main__":
    main()

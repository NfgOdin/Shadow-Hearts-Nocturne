#!/usr/bin/env python3
# Written by NFG.
"""Disc-free test for scripts/koudelka_versions.py: movie list math and a full install from synthetic sectors."""
from __future__ import annotations

import json
import os
import shutil
import struct
import sys
import tempfile

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(REPO_ROOT, "scripts"))
import koudelka_versions as kv  # noqa: E402

FAILURES = 0


def check(label: str, ok: bool) -> None:
    global FAILURES
    print(("[PASS] " if ok else "[FAIL] ") + label)
    if not ok:
        FAILURES += 1


def str_sector(frame: int, video: bool = True) -> bytes:
    buf = bytearray(2352)
    buf[0:12] = kv.SYNC
    buf[15] = 2
    sub = bytes([1, 1, 0x48 if video else 0x64, 0])
    buf[16:20] = sub
    buf[20:24] = sub
    if video:
        buf[24:26] = b"\x60\x01"
        buf[32:36] = frame.to_bytes(4, "little")
    return bytes(buf)


def test_stop_math() -> None:
    # The release's own numbers: SC10 (75,948,032 bytes) stops at 3235, SC00 at 1413.
    check("release SC10 stop frame", 75_948_032 // kv.STOP_DIVISOR - kv.STOP_BIAS == 3235)
    check("release SC00 stop frame", 33_302_528 // kv.STOP_DIVISOR - kv.STOP_BIAS == 1413)
    for last in (50, 323, 1425, 3425):
        n = kv.stop_length_for(last)
        check(f"length for last frame {last} is whole sectors", n % kv.XA_SECTOR_BYTES == 0)
        check(f"length for last frame {last} stops {kv.STOP_MARGIN} early",
              n // kv.STOP_DIVISOR - kv.STOP_BIAS == last - kv.STOP_MARGIN)
    try:
        kv.stop_length_for(5)
        check("too-short movie refused", False)
    except ValueError:
        check("too-short movie refused", True)


def test_patch_diskno() -> None:
    d = bytearray(2896)
    d[0:16] = b"KoudelkaDiscNo3\x00"
    struct.pack_into("<II", d, 0x290, 121119, 75_948_032)
    struct.pack_into("<II", d, 0x2D0, 135663, 33_975_744)
    out = kv.patch_diskno(bytes(d), 121119, 80_099_104)
    check("patched record length", struct.unpack_from("<II", out, 0x290) == (121119, 80_099_104))
    check("everything else unchanged", out[:0x294] == bytes(d[:0x294]) and out[0x298:] == bytes(d[0x298:]))
    try:
        kv.patch_diskno(bytes(d), 999, 1)
        check("unknown LBA refused", False)
    except ValueError:
        check("unknown LBA refused", True)


def test_install() -> None:
    tmp = tempfile.mkdtemp(prefix="kdl_versions_test_")
    try:
        # A raw "prototype disc": 10 padding sectors, then a 40-sector movie at LBA 10
        # whose last video frame is 30 and whose last sectors are audio.
        disc = os.path.join(tmp, "proto.bin")
        with open(disc, "wb") as f:
            for _ in range(10):
                f.write(str_sector(0, video=False))
            for i in range(40):
                f.write(str_sector(i * 30 // 35, video=i < 36))
        # The player's installed release: a movie list with the movie at LBA 500.
        game = os.path.join(tmp, "koudelka")
        df = os.path.join(game, "disc_files")
        os.makedirs(os.path.join(df, "d3"))
        diskno = bytearray(2896)
        struct.pack_into("<II", diskno, 0x290, 500, 20 * 2336)
        with open(os.path.join(df, "d3", "DISKNO3.BIN"), "wb") as f:
            f.write(diskno)
        with open(os.path.join(df, "disc_manifest.tsv"), "w", newline="\n") as f:
            f.write("FILE\t3\t400\t2\t2896\tF1\tBIN/DISKNO3.BIN\td3/DISKNO3.BIN\t00\n")
            f.write("FILE\t3\t500\t20\t40960\tRAW2352\tMOVIE/SC10.STR\td3/SC10.STR\t00\n")
        extra = kv.CATALOGUE[0]
        mods = os.path.join(game, "mods")
        root = kv.install(kv.Found(extra, disc, False, 10, 40), mods, log=lambda *_: None)
        movie = os.path.join(root, "files", "MOVIE", "SC10.STR")
        check("movie copied whole", os.path.getsize(movie) == 40 * 2352)
        check("last frame read from the copy", kv.last_str_frame(movie) == 30)
        with open(os.path.join(root, "files", "BIN", "DISKNO3.BIN"), "rb") as f:
            new = f.read()
        lba, length = struct.unpack_from("<II", new, 0x290)
        check("movie list keeps the slot LBA", lba == 500)
        check("movie list stop lands 12 frames early", length // kv.STOP_DIVISOR - kv.STOP_BIAS == 18)
        with open(os.path.join(root, "mod.json"), encoding="utf-8") as f:
            check("mod.json is a Koudelka content mod", json.load(f)["game"] == "koudelka")
        check("no staging folder left", not os.path.exists(root + ".new"))
        # Reinstall over our own mod works; a folder we did not make is left alone.
        kv.install(kv.Found(extra, disc, False, 10, 40), mods, log=lambda *_: None)
        check("reinstall keeps the marker", os.path.isfile(os.path.join(root, kv.MARKER_FILE)))
        os.remove(os.path.join(root, kv.MARKER_FILE))
        try:
            kv.install(kv.Found(extra, disc, False, 10, 40), mods, log=lambda *_: None)
            check("foreign mod folder refused", False)
        except RuntimeError:
            check("foreign mod folder refused", os.path.isfile(movie))
        # A movie list without the movie's LBA fails and leaves nothing half made.
        shutil.rmtree(root)
        struct.pack_into("<II", diskno, 0x290, 777, 1)
        with open(os.path.join(df, "d3", "DISKNO3.BIN"), "wb") as f:
            f.write(diskno)
        try:
            kv.install(kv.Found(extra, disc, False, 10, 40), mods, log=lambda *_: None)
            check("mismatched movie list refused", False)
        except ValueError:
            check("mismatched movie list refused", not os.path.exists(root) and not os.path.exists(root + ".new"))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    test_stop_math()
    test_patch_diskno()
    test_install()
    if FAILURES:
        print(f"koudelka_versions_test FAILED ({FAILURES})")
        return 1
    print("koudelka_versions_test PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())

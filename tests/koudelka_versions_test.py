#!/usr/bin/env python3
# Written by NFG.
"""Disc-free test for scripts/koudelka_versions.py: movie list math and a full install from synthetic sectors."""
from __future__ import annotations

import dataclasses
import hashlib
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


def make_str(frames: list[tuple[int, int, int]], tail: int = 0) -> bytes:
    """A raw stream of (frame, sector count, picture byte) with an audio sector at every 8th place."""
    video = []
    for n, count, pic in frames:
        for chunk in range(count):
            s = bytearray(str_sector(n))
            s[28:30] = chunk.to_bytes(2, "little")
            s[30:32] = count.to_bytes(2, "little")
            s[56:60] = bytes([pic, chunk, 0xAB, 0xCD])
            video.append(bytes(s))
    for _ in range(tail):  # zero-filled data sectors, like the end of the real file
        s = bytearray(str_sector(0))
        s[24:] = bytes(len(s) - 24)
        video.append(bytes(s))
    out = []
    while video:
        if len(out) % 8 == 7:
            a = bytearray(str_sector(0, video=False))
            a[24:28] = len(out).to_bytes(4, "little")
            out.append(bytes(a))
        else:
            out.append(video.pop(0))
    # Give every place its own address, to see that it stays put.
    return b"".join(s[:12] + i.to_bytes(3, "little") + s[15:] for i, s in enumerate(out))


def test_clean_cut() -> None:
    # Extra: frames 1-10, where 1-3 and 6 exist only there. Release frame N is extra frame N + 3.
    # The two use 8 and 9 sectors on different frames, and the release needs one sector more.
    extra = make_str([(n, 8 if n % 4 == 0 else 9, 100 + n) for n in range(1, 11)], tail=3)
    release = make_str([(n, 8 if n == 4 else 9, 200 + n) for n in range(1, 8)])
    cut = kv.CleanCut(offset=3, keep=((1, 3), (6, 6)), name="Clean", description="d",
                      extra_sha256=hashlib.sha256(extra).hexdigest(),
                      release_sha256=hashlib.sha256(release).hexdigest())
    out = kv.build_clean_str(extra, release, cut)
    sec = [out[i:i + 2352] for i in range(0, len(out), 2352)]
    old = [extra[i:i + 2352] for i in range(0, len(extra), 2352)]
    check("clean cut keeps the stream length", len(out) == len(extra))
    check("clean cut keeps every audio sector", all(a == b for a, b in zip(sec, old) if b[18] & 4))
    check("clean cut keeps every sector address", all(a[:16] == b[:16] for a, b in zip(sec, old)))
    got = [(int.from_bytes(s[32:36], "little"), s[56], s[57]) for s in sec if s[24:26] == b"\x60\x01"]
    want = []
    for n in range(1, 11):
        kept = n <= 3 or n == 6
        count = (8 if n % 4 == 0 else 9) if kept else (8 if n - 3 == 4 else 9)
        want += [(n, 100 + n if kept else 200 + n - 3, c) for c in range(count)]
    check("clean cut has every frame in order from the right movie", got == want)
    try:
        kv.build_clean_str(extra, make_str([(1, 9, 1)]), cut)
        check("release without the needed frame refused", False)
    except ValueError:
        check("release without the needed frame refused", True)
    try:
        tight = make_str([(n, 8, n) for n in range(1, 11)])
        kv.build_clean_str(tight, release, cut)
        check("movie without enough room refused", False)
    except ValueError:
        check("movie without enough room refused", True)

    tmp = tempfile.mkdtemp(prefix="kdl_versions_clean_")
    try:
        disc = os.path.join(tmp, "proto.bin")
        with open(disc, "wb") as f:
            f.write(extra)
        game = os.path.join(tmp, "koudelka")
        df = os.path.join(game, "disc_files")
        os.makedirs(df)
        diskno = bytearray(2896)
        struct.pack_into("<II", diskno, 0x290, 500, 1)
        with open(os.path.join(df, "DISKNO3.BIN"), "wb") as f:
            f.write(diskno)
        with open(os.path.join(df, "SC10.raw"), "wb") as f:
            f.write(release)
        with open(os.path.join(df, "disc_manifest.tsv"), "w", newline="\n") as f:
            f.write("FILE\t3\t400\t2\t2896\tF1\tBIN/DISKNO3.BIN\tDISKNO3.BIN\t00\n")
            f.write("FILE\t3\t500\t70\t1\tRAW2352\tMOVIE/SC10.STR\tSC10.raw\t00\n")
        item = dataclasses.replace(kv.CATALOGUE[0], clean=cut)
        found = kv.Found(item, disc, False, 0, len(extra) // 2352)
        mods = os.path.join(game, "mods")
        margin, kv.STOP_MARGIN = kv.STOP_MARGIN, 2  # ten frames are shorter than the real margin
        try:
            root = kv.install(found, mods, log=lambda *_: None, subtitles=False)
            movie = os.path.join(root, "files", "MOVIE", "SC10.STR")
            with open(movie, "rb") as f:
                check("install without subtitles writes the clean cut", f.read() == out)
            with open(os.path.join(root, "mod.json"), encoding="utf-8") as f:
                check("mod name says which version it is", json.load(f)["name"] == "Clean")
            kv.install(found, mods, log=lambda *_: None)
            with open(movie, "rb") as f:
                check("importing again brings the subtitles back", f.read() == extra)
            with open(os.path.join(df, "SC10.raw"), "ab") as f:
                f.write(bytes(2352))
            try:
                kv.install(found, mods, log=lambda *_: None, subtitles=False)
                check("unknown release movie refused", False)
            except ValueError:
                with open(movie, "rb") as f:
                    check("unknown release movie refused, old mod kept", f.read() == extra)
        finally:
            kv.STOP_MARGIN = margin
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    test_stop_math()
    test_clean_cut()
    test_patch_diskno()
    test_install()
    if FAILURES:
        print(f"koudelka_versions_test FAILED ({FAILURES})")
        return 1
    print("koudelka_versions_test PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())

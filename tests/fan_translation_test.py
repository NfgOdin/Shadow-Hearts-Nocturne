#!/usr/bin/env python3
# Written by NFG.
"""Disc-free regression tests for PAL serial recognition, dynamic SH2 MWo3 overlay
window derivation, and xdelta3 patch validation.
"""
from __future__ import annotations

import os
import struct
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "scripts"))

import koudelka_prepare  # noqa: E402
import nocturne_setup  # noqa: E402
import sh2_prepare_overlays  # noqa: E402
import xdelta_patch  # noqa: E402


def test_serial_recognition() -> None:
    # NTSC-U & PAL PS2 serials
    assert nocturne_setup.PS2_SERIAL_TO_SLOT["SLUS_203.47"] == "sh1"
    assert nocturne_setup.PS2_SERIAL_TO_SLOT["SLES_506.77"] == "sh1"
    assert nocturne_setup.PS2_SERIAL_TO_SLOT["SLES_508.22"] == "sh1"
    assert nocturne_setup.PS2_SERIAL_TO_SLOT["SLUS_210.41"] == "sh2_d1"
    assert nocturne_setup.PS2_SERIAL_TO_SLOT["SLES_820.30"] == "sh2_d1"
    assert nocturne_setup.PS2_SERIAL_TO_SLOT["SLUS_210.44"] == "sh2_d2"
    assert nocturne_setup.PS2_SERIAL_TO_SLOT["SLES_820.31"] == "sh2_d2"
    assert nocturne_setup.PS2_SERIAL_TO_SLOT["SLUS_213.26"] == "sh3"
    assert nocturne_setup.PS2_SERIAL_TO_SLOT["SLES_547.11"] == "sh3"

    # Filename fallback for CHD/CSO (including SH3 Undub / Roman numeral / short-code edge cases)
    assert nocturne_setup._guess_ps2_slot_from_filename("Shadow_Hearts_SLES-50677.chd") == "sh1"
    assert nocturne_setup._guess_ps2_slot_from_filename("Shadow Hearts (Undub).chd") == "sh1"
    assert nocturne_setup._guess_ps2_slot_from_filename("Shadow Hearts 2 (Undub) Disc 1.chd") == "sh2_d1"
    assert nocturne_setup._guess_ps2_slot_from_filename("Shadow Hearts II Disc 2.chd") == "sh2_d2"
    assert nocturne_setup._guess_ps2_slot_from_filename("SH2_SLES_820.30_ES.chd") == "sh2_d1"
    assert nocturne_setup._guess_ps2_slot_from_filename("SH2_SLES_820.31_ES.chd") == "sh2_d2"
    assert nocturne_setup._guess_ps2_slot_from_filename("Shadow Hearts 3 (Undub).chd") == "sh3"
    assert nocturne_setup._guess_ps2_slot_from_filename("Shadow Hearts III.chd") == "sh3"
    assert nocturne_setup._guess_ps2_slot_from_filename("SH3_SLES_547.11.chd") == "sh3"

    # JP serials + Disc A/B naming fallback for compressed .chd files
    assert nocturne_setup._guess_ps2_slot_from_filename("SLPS-25041.chd") == "sh1"
    assert nocturne_setup._guess_ps2_slot_from_filename("SLPM-66071.chd") == "sh3"
    assert nocturne_setup._guess_ps2_slot_from_filename("SLPS-73214 Disc A.chd") == "sh2_d1"
    assert nocturne_setup._guess_ps2_slot_from_filename("SLPS-73214 Disc B.chd") == "sh2_d2"
    assert nocturne_setup._guess_ps2_slot_from_filename("SH2_DC_(B).chd") == "sh2_d2"
    assert nocturne_setup._guess_ps2_slot_from_filename("SLPS-73214_B.chd") == "sh2_d2"
    assert nocturne_setup._guess_ps2_slot_from_filename("Shadow_Hearts_2_Disc_1.chd") == "sh2_d1"
    assert nocturne_setup._guess_ps2_slot_from_filename("Shadow_Hearts_2.chd") == "sh2_d1"

    assert sh2_prepare_overlays.is_disc2_filename("SLPS-73214 Disc A.chd") is False
    assert sh2_prepare_overlays.is_disc2_filename("SLPS-73214 Disc B.chd") is True
    assert sh2_prepare_overlays.is_disc2_filename("SH2_DC_A.iso") is False
    assert sh2_prepare_overlays.is_disc2_filename("SH2_DC_B.iso") is True
    assert sh2_prepare_overlays.is_disc2_filename("Shadow_Hearts_2_CHS.chd") is False

    # Koudelka NTSC-U + PAL UK/ES
    assert koudelka_prepare.KOUDELKA_SERIALS["SLUS_010.51"] == 1
    assert koudelka_prepare.KOUDELKA_SERIALS["SLES_028.97"] == 1
    assert koudelka_prepare.KOUDELKA_SERIALS["SLES_328.97"] == 4
    assert koudelka_prepare.KOUDELKA_SERIALS["SLES_029.01"] == 1
    assert koudelka_prepare.KOUDELKA_SERIALS["SLES_329.01"] == 4


def _make_minimal_elf() -> bytes:
    # Minimal 32-bit little-endian ELF header with 0 phdrs / 0 shdrs
    hdr = bytearray(52)
    hdr[0:4] = b"\x7fELF"
    hdr[4] = 1  # ELFCLASS32
    hdr[5] = 1  # ELFDATA2LSB
    hdr[6] = 1  # EV_CURRENT
    struct.pack_into("<HHI", hdr, 16, 2, 8, 1)  # ET_EXEC, EM_MIPS
    struct.pack_into("<I", hdr, 28, 52)  # e_phoff
    struct.pack_into("<HHH", hdr, 40, 52, 32, 0)  # ehsize, phentsize, phnum=0
    return bytes(hdr)


def _make_mwo3_overlay(vaddr: int) -> bytes:
    blob = bytearray(0x200)
    # magic="MWo3", ov_id=1, vaddr, text_sz=0x100, data_sz=0, bss_sz=0, init_s=0, init_e=0
    struct.pack_into("<8I", blob, 0, 0x336F574D, 1, vaddr, 0x100, 0, 0, 0, 0)
    # MIPS prologue `addiu sp, sp, -0x20` (0x27BDFFE0) at offset 0x80
    struct.pack_into("<I", blob, 0x80, 0x27BDFFE0)
    return bytes(blob)


def test_sh2_pal_dynamic_overlays() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        disc1 = os.path.join(tmp, "disc1_files")
        layer0 = os.path.join(disc1, "layer0")
        game_dir = os.path.join(tmp, "game")
        os.makedirs(layer0, exist_ok=True)
        os.makedirs(game_dir, exist_ok=True)

        with open(os.path.join(disc1, "disc_manifest.tsv"), "w", encoding="utf-8") as mf:
            mf.write("# synthetic PAL SH2 disc\n")
            for fn in ("SYSTEM.CNF", "SLES_820.30", "OPENING.BIN", "FIELD.BIN", "BATTLE.BIN"):
                mf.write(f"FILE\t0\t0\t0\t{fn}\tlayer0/{fn}\n")

        with open(os.path.join(layer0, "SYSTEM.CNF"), "wb") as f:
            f.write(b"BOOT2 = cdrom0:\\SLES_820.30;1\r\nVER = 1.00\r\nVMODE = PAL\r\n")
        with open(os.path.join(layer0, "SLES_820.30"), "wb") as f:
            f.write(_make_minimal_elf())
        # Place PAL overlays at 0x00462A80 -> expected dynamic window_base = 0x00460000
        for ov in ("OPENING.BIN", "FIELD.BIN", "BATTLE.BIN"):
            with open(os.path.join(layer0, ov), "wb") as f:
                f.write(_make_mwo3_overlay(0x00462A80))

        boot_name = sh2_prepare_overlays.prepare(game_dir, disc1)
        assert boot_name == "SLES_820.30", f"Unexpected boot_name: {boot_name}"
        assert os.path.isfile(os.path.join(game_dir, "disc", "SLES_820.30"))
        ov_files = os.listdir(os.path.join(game_dir, "overlays"))
        assert ov_files and all(fn.startswith("00460000_") for fn in ov_files), f"Unexpected overlay tags: {ov_files}"
        entries = open(os.path.join(game_dir, "entries.txt"), "r", encoding="utf-8").read()
        assert ":2b00" in entries.lower(), f"Expected overlay prologue entry 0x2b00 in entries.txt, got: {entries!r}"


def test_xdelta_validation() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        fake_iso = os.path.join(tmp, "game.iso")
        fake_ppf = os.path.join(tmp, "trans.ppf")
        open(fake_iso, "wb").write(b"0" * 16)
        open(fake_ppf, "wb").write(b"PPF30")

        try:
            xdelta_patch.apply_xdelta_patch(fake_iso, fake_ppf, os.path.join(tmp, "out.iso"), ROOT)
            raise AssertionError("Expected RuntimeError for unsupported .ppf patch")
        except RuntimeError as exc:
            assert ".ppf" in str(exc).lower() and ".xdelta" in str(exc).lower()

        try:
            xdelta_patch.apply_xdelta_patch(fake_iso, os.path.join(tmp, "missing.xdelta"), os.path.join(tmp, "out.iso"), ROOT)
            raise AssertionError("Expected RuntimeError for missing patch file")
        except RuntimeError as exc:
            assert "not found" in str(exc).lower()


def test_sh2_jp_dc_two_disc_and_scanner() -> None:
    def make_synthetic_ps2_iso(path: str, serial: str, pvd_marker: str) -> None:
        # 32 sectors: 16 PVD (marker at +190), 20 root dir, 21 SYSTEM.CNF
        img = bytearray(32 * 2048)
        img[16 * 2048 : 16 * 2048 + 6] = b"\x01CD001"
        struct.pack_into("<I", img, 16 * 2048 + 80, 32)
        struct.pack_into("<I", img, 16 * 2048 + 158, 20)
        struct.pack_into("<I", img, 16 * 2048 + 166, 2048)
        mk_b = pvd_marker.encode("ascii")
        img[16 * 2048 + 190 : 16 * 2048 + 190 + len(mk_b)] = mk_b

        cnf = f"BOOT2 = cdrom0:\\{serial};1\r\nVER = 1.00\r\n".encode("ascii")
        rec = bytearray(34 + len("SYSTEM.CNF;1"))
        rec[0] = len(rec)
        struct.pack_into("<I", rec, 2, 21)
        struct.pack_into("<I", rec, 10, len(cnf))
        rec[32] = len("SYSTEM.CNF;1")
        rec[33 : 33 + rec[32]] = b"SYSTEM.CNF;1"
        img[20 * 2048 : 20 * 2048 + len(rec)] = rec
        img[21 * 2048 : 21 * 2048 + len(cnf)] = cnf
        with open(path, "wb") as f:
            f.write(img)

    with tempfile.TemporaryDirectory() as tmp:
        # 1. Verify same-serial SLPS_732.14 Disc 1 (marker '0') & Disc 2 (marker '1') detection
        dc1_iso = os.path.join(tmp, "SH2_DC_A.iso")
        dc2_iso = os.path.join(tmp, "SH2_DC_B.iso")
        make_synthetic_ps2_iso(dc1_iso, "SLPS_732.14", "0")
        make_synthetic_ps2_iso(dc2_iso, "SLPS_732.14", "1")
        assert sh2_prepare_overlays.detect_disc_number(dc1_iso) == 1
        assert sh2_prepare_overlays.detect_disc_number(dc2_iso) == 2

        # 2. Verify scanner promotes JP DC over JP Original (SLPS_253.34) automatically
        jp_orig_iso = os.path.join(tmp, "SH2_Orig.iso")
        make_synthetic_ps2_iso(jp_orig_iso, "SLPS_253.34", "0")
        scanned = nocturne_setup.scan_folder_for_discs(tmp)
        assert scanned["sh2_d1"] == dc1_iso
        assert scanned["sh2_d2"] == dc2_iso
        assert scanned["sh2_base_serial"] == "SLPS_732.14"
        assert scanned["sh2_dc_d1"] is None

        # 3. Verify 2-disc unpacked SLPS_732.14 passes sh2_prepare_overlays.prepare() cleanly
        def make_unpacked_dc(folder: str, marker: str, total_sectors: int = 1938079) -> None:
            l0 = os.path.join(folder, "layer0")
            os.makedirs(l0, exist_ok=True)
            pvd = bytearray(2048)
            pvd[0:6] = b"\x01CD001"
            pvd[190 : 190 + len(marker)] = marker.encode("ascii")
            with open(os.path.join(folder, "disc_meta.bin"), "wb") as mf:
                mf.write(pvd)
            with open(os.path.join(folder, "disc_manifest.tsv"), "w", encoding="utf-8") as mf:
                mf.write(f"TOTAL_SECTORS\t{total_sectors}\tLAYER1_START\t0\n")
                mf.write("META\t16\t1\t0\n")
                for fn in ("SYSTEM.CNF", "SLPS_732.14", "OPENING.BIN", "FIELD.BIN", "BATTLE.BIN"):
                    mf.write(f"FILE\t0\t0\t0\t{fn}\tlayer0/{fn}\n")
            with open(os.path.join(l0, "SYSTEM.CNF"), "wb") as f:
                f.write(b"BOOT2 = cdrom0:\\SLPS_732.14;1\r\nVER = 1.00\r\n")
            with open(os.path.join(l0, "SLPS_732.14"), "wb") as f:
                f.write(_make_minimal_elf())
            for ov in ("OPENING.BIN", "FIELD.BIN", "BATTLE.BIN"):
                with open(os.path.join(l0, ov), "wb") as f:
                    f.write(_make_mwo3_overlay(0x0045C000))

        u1 = os.path.join(tmp, "disc1_files")
        u2 = os.path.join(tmp, "disc2_files")
        gdir = os.path.join(tmp, "game_jp_dc")
        make_unpacked_dc(u1, "0", 1938079)
        make_unpacked_dc(u2, "1", 2230852)
        boot = sh2_prepare_overlays.prepare(gdir, u1, u2)
        assert boot == "SLPS_732.14"

        # Passing Disc 2 as Disc 1 must be rejected cleanly
        try:
            sh2_prepare_overlays.prepare(gdir, u2, u1)
            raise AssertionError("Expected RuntimeError when passing JP DC Disc 2 as Disc 1")
        except RuntimeError as exc:
            assert "Disc 2" in str(exc)

        # 4. Rebuilt fan-translation SLPS_732.14 where both discs report PVD '0':
        #    different layouts (1938079 vs 2230852 sectors) MUST succeed, while
        #    identical layouts (same disc supplied twice) MUST still be rejected.
        u2_rebuilt = os.path.join(tmp, "disc2_rebuilt_files")
        u1_copy = os.path.join(tmp, "disc1_copy_files")
        make_unpacked_dc(u2_rebuilt, "0", 2230852)
        make_unpacked_dc(u1_copy, "0", 1938079)
        boot = sh2_prepare_overlays.prepare(gdir, u1, u2_rebuilt)
        assert boot == "SLPS_732.14"

        try:
            sh2_prepare_overlays.prepare(gdir, u1, u1_copy)
            raise AssertionError("Expected RuntimeError when identical SLPS_732.14 disc layout is provided twice")
        except RuntimeError as exc:
            assert "Disc 1" in str(exc)

        # 5. Blank-PVD Disc A / Disc B filename fallback + rebuilt PVD-'0' Disc B scanner routing
        blank_dir = os.path.join(tmp, "blank_pvd_scan")
        os.makedirs(blank_dir, exist_ok=True)
        blank_a = os.path.join(blank_dir, "SLPS_732.14_Disc_A.iso")
        blank_b = os.path.join(blank_dir, "SLPS_732.14_Disc_B.iso")
        make_synthetic_ps2_iso(blank_a, "SLPS_732.14", "")
        make_synthetic_ps2_iso(blank_b, "SLPS_732.14", "")
        assert sh2_prepare_overlays.detect_disc_number(blank_a) == 1
        assert sh2_prepare_overlays.detect_disc_number(blank_b) == 2

        rebuilt_dir = os.path.join(tmp, "rebuilt_pvd0_scan")
        os.makedirs(rebuilt_dir, exist_ok=True)
        reb_a = os.path.join(rebuilt_dir, "SH2_DC_A.iso")
        reb_b = os.path.join(rebuilt_dir, "SH2_DC_B.iso")
        make_synthetic_ps2_iso(reb_a, "SLPS_732.14", "0")
        make_synthetic_ps2_iso(reb_b, "SLPS_732.14", "0")
        scanned_reb = nocturne_setup.scan_folder_for_discs(rebuilt_dir)
        assert scanned_reb["sh2_d1"] == reb_a
        assert scanned_reb["sh2_d2"] == reb_b


if __name__ == "__main__":
    test_serial_recognition()
    test_sh2_pal_dynamic_overlays()
    test_xdelta_validation()
    test_sh2_jp_dc_two_disc_and_scanner()
    print("fan_translation_test: ALL PASSED")

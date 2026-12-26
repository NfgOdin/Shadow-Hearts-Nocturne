#!/usr/bin/env python3
# Written by NFG.
"""Disc-free unit tests for Shadow Hearts: Covenant Director's Cut clean-room upgrader."""
from __future__ import annotations

import os
import struct
import sys

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(REPO_ROOT, "scripts"))

import sh2_dc_msc as msc  # noqa: E402
import sh2_dc_translate as tr  # noqa: E402
import sh2_dc_upgrade as dc  # noqa: E402


def test_pkf_key_roundtrip() -> None:
    for name in ("FIELD.BIN", "KS_00_U.MSC", "SH3_SP.LSD", "006W00.SSE", "_QUIZ.MPS", "TAILOR.DAT"):
        enc = dc.encode_pkf_key(name)
        assert len(enc) == 8
        assert dc.decode_pkf_key(enc) == name, f"round-trip failed for {name}: {dc.decode_pkf_key(enc)!r}"


def test_pkf_tree_insert_and_serialize() -> None:
    # Build synthetic 2-level PKFINFO.TBL:
    # root: [FIELD.BIN, FIELD(dir -> 2), LSD(dir -> 5)]
    # FIELD: [MPS(dir -> 1), OLD.DAT]
    # MPS: [A.MSC]
    # LSD: [N001.LSD]
    ents = [
        (dc.encode_pkf_key("FIELD.BIN"), 0, 1024),
        (dc.encode_pkf_key("FIELD"), 0, 0x80000000 | (3 * 16)),
        (dc.encode_pkf_key("LSD"), 0, 0x80000000 | (6 * 16)),
        # idx 3 (FIELD children)
        (dc.encode_pkf_key("MPS"), 128, 0x80000000 | (2 * 16)),
        (dc.encode_pkf_key("OLD.DAT"), 256, 512),
        # idx 5 (FIELD/MPS children)
        (dc.encode_pkf_key("A.MSC"), 0, 400),
        # idx 6 (LSD children)
        (dc.encode_pkf_key("N001.LSD"), 0, 8192),
    ]
    raw = struct.pack("<HHI", len(ents), 16, len(ents) * 16) + b"\x00" * 8
    raw += b"".join(k + struct.pack("<II", o, s) for k, o, s in ents)

    tbl = dc.PkfTable(raw)
    files = tbl.list_files()
    assert files["FIELD/MPS/A.MSC"] == ("FIELD.PKB", 128, 400)
    assert files["LSD/N001.LSD"] == ("LSD.PKB", 0, 8192)

    # Add a new DC file and replace an existing one
    tbl.set_or_add_file("FIELD/MPS/KS_00_U.MSC", 128 + 1024, 30000)
    tbl.set_or_add_file("LSD/N001.LSD", 4096, 9000)
    tbl.set_or_add_file("LSD/SH3_SP.LSD", 8192, 50000)

    rebuilt = tbl.serialize()
    tbl2 = dc.PkfTable(rebuilt)
    f2 = tbl2.list_files()
    assert f2["FIELD/MPS/A.MSC"] == ("FIELD.PKB", 128, 400)
    assert f2["FIELD/MPS/KS_00_U.MSC"] == ("FIELD.PKB", 128 + 1024, 30000)
    assert f2["LSD/N001.LSD"] == ("LSD.PKB", 4096, 9000)
    assert f2["LSD/SH3_SP.LSD"] == ("LSD.PKB", 8192, 50000)


def test_tailor_dat_splice() -> None:
    def make_tailor(count: int, msg_extra_empty: bool) -> bytes:
        entries = []
        for i in range(count - 1):
            entries.append((b"mdl\x00", struct.pack("<4I", i, i + 1, i + 2, i + 3)))
        # Last entry: msg\0 with 22 entries, slot 21 empty if US
        n = 22
        offs = []
        pool = bytearray()
        for i in range(n):
            offs.append(len(pool))
            if i == 21 and msg_extra_empty:
                pool += b"\x00"
            else:
                pool += f"Dress{i}\x00".encode("ascii")
        msg = struct.pack("<H", n) + struct.pack(f"<{n}H", *offs) + bytes(pool)
        entries.append((b"msg\x00", msg))

        first = (8 + 8 * len(entries) + 15) & ~15
        body = bytearray()
        eoffs = []
        for _, d in entries:
            eoffs.append(first + len(body))
            body += d + bytes(-len(d) % 16)
        hdr = bytearray(first)
        struct.pack_into("<II", hdr, 0, len(entries), first + len(body))
        for i, (t, _) in enumerate(entries):
            hdr[8 + 8 * i : 12 + 8 * i] = t
            struct.pack_into("<I", hdr, 12 + 8 * i, eoffs[i])
        return bytes(hdr) + bytes(body)

    us_td = make_tailor(31, msg_extra_empty=True)
    dc_td = make_tailor(32, msg_extra_empty=False)
    merged = dc.patch_tailor_dat(us_td, dc_td)
    cnt, total = struct.unpack_from("<II", merged, 0)
    assert cnt == 32
    assert total == len(merged)
    assert dc.FOOL_COSTUME_DESC.encode("ascii") in merged


def test_us_font_tilde() -> None:
    import sh2_dc_msc as msc
    assert msc.us_font_text(b"Kya~!") == b"Kya...!"
    assert msc.us_font_text(b"First ~ Cannes ~ Temple") == b"First - Cannes - Temple"
    assert msc.localize_line("\uff5e".encode("cp932"), {}) == b"..."


def test_ks00_caption_fits() -> None:
    import sh2_dc_msc as msc
    # the typed lines have 12, 12 and 10 string slots of up to 3 characters, in a 20-column window (40 half-width)
    for line, slots in zip(msc.KS00_CAPTION, (12, 12, 10)):
        assert line.isascii() and "~" not in line, line
        assert len(line) <= slots * msc.KS00_SLOT_CHARS and len(line) <= 2 * msc.KS00_COLUMNS[1], line
    # a script that is not the DC's KS_00_U is refused, not half patched
    try:
        msc.ks00_opening_caption(b"\x00" * 0x20 + b"EVNT" + b"\x00" * 0x2C)
        raise AssertionError("expected ValueError")
    except ValueError:
        pass


def test_sse_bank_id_preserve() -> None:
    us = bytearray(64)
    us[0:4] = b"SDRH"
    struct.pack_into("<I", us, 0x0C, 0x9005)
    struct.pack_into("<H", us, 0x2A, 0x9005)
    jp = bytearray(64)
    jp[0:4] = b"SDRH"
    struct.pack_into("<I", jp, 0x0C, 0x9006)
    struct.pack_into("<H", jp, 0x2A, 0x9006)
    jp[48:64] = b"\xAB" * 16

    patched = dc.patch_sse_voice_bank(bytes(us), bytes(jp))
    assert struct.unpack_from("<I", patched, 0x0C)[0] == 0x9005
    assert struct.unpack_from("<H", patched, 0x2A)[0] == 0x9005
    assert patched[48:64] == b"\xAB" * 16

    # 009W08: same bank number in both, different wave-bank ID; the US wave-bank ID is still kept
    struct.pack_into("<I", jp, 0x0C, 0x9005)
    struct.pack_into("<H", jp, 0x2A, 0x9009)
    patched = dc.patch_sse_voice_bank(bytes(us), bytes(jp))
    assert struct.unpack_from("<H", patched, 0x2A)[0] == 0x9005


def test_lsdh_pcms_swap_and_sbtd_graft() -> None:
    def make_lsd(rate: int, pcms_payload: bytes, sbtd_payload: bytes) -> bytes:
        hdr = bytearray(0x40)
        hdr[0:4] = b"LSDH"
        # Track 0: SBTD (2 qwords = 32 bytes)
        t0 = bytearray(32)
        t0[0:4] = b"SBTD"
        struct.pack_into("<HH", t0, 0x10, 2, 0)
        struct.pack_into("<I", t0, 0x18, (len(sbtd_payload) + 15) // 16)
        # Track 1: PCMS (4 qwords = 64 bytes)
        t1 = bytearray(64)
        t1[0:4] = b"PCMS"
        struct.pack_into("<HH", t1, 0x10, 4, 2)
        struct.pack_into("<II", t1, 0x24, (rate << 16) | 2, len(pcms_payload) // 2)
        # Packets: SBTD + 2 PCMS packets + terminator
        half = len(pcms_payload) // 2
        p0 = struct.pack("<4I", 0, 0, len(sbtd_payload) // 16, 0) + sbtd_payload
        p1 = struct.pack("<4I", 1, 0, half // 16, 0) + pcms_payload[:half]
        p2 = struct.pack("<4I", 1, 1, half // 16, 0) + pcms_payload[half:]
        end = struct.pack("<4I", 0xFFFFFFFF, 0, 0, 0)
        return bytes(hdr + t0 + t1 + p0 + p1 + p2 + end)

    us_lsd = make_lsd(48000, b"\x11" * 64, b"EN_SUBS_________" * 2)
    dc_lsd = make_lsd(48000, b"\x22" * 64, b"JP_SUBS_________" * 1)
    swapped, st = dc.swap_lsd_pcms_audio(us_lsd, dc_lsd)
    assert st == "swapped"
    assert b"EN_SUBS_________" in swapped
    assert b"\x22" * 32 in swapped
    assert b"\x11" * 32 not in swapped

    # Rate mismatch cleanly skipped
    dc_44 = make_lsd(44100, b"\x33" * 64, b"JP_SUBS_________")
    kept, st2 = dc.swap_lsd_pcms_audio(us_lsd, dc_44)
    assert st2 == "skipped_rate"
    assert kept == us_lsd

    # SBTD subtitle graft into DC movie
    grafted = dc.graft_lsd_sbtd_subtitles(dc_lsd, us_lsd)
    assert b"EN_SUBS_________" in grafted
    assert b"\x22" * 32 in grafted


def test_iso_meta_patch() -> None:
    # 2 sectors in disc_meta.bin: sector 16 (PVD) + sector 17 (root dir with PKFINFO.TBL)
    pvd = bytearray(2048)
    pvd[0:6] = b"\x01CD001"
    struct.pack_into("<I", pvd, 80, 1000)
    struct.pack_into(">I", pvd, 84, 1000)

    rdir = bytearray(2048)
    nm = b"PKFINFO.TBL;1"
    rec = bytearray(34 + len(nm))
    rec[0] = len(rec)
    struct.pack_into("<I", rec, 2, 50)
    struct.pack_into(">I", rec, 6, 50)
    struct.pack_into("<I", rec, 10, 71680)
    struct.pack_into(">I", rec, 14, 71680)
    rec[32] = len(nm)
    rec[33 : 33 + len(nm)] = nm
    rdir[0 : len(rec)] = rec

    patched = dc._patch_iso_dir_and_pvd(
        bytes(pvd + rdir),
        [(16, 2, 0)],
        old_tbl_lba=50,
        old_tbl_size=71680,
        new_tbl_lba=2000,
        new_tbl_size=74000,
        new_total_sectors=2040,
    )
    assert struct.unpack_from("<I", patched, 80)[0] == 2040
    assert struct.unpack_from(">I", patched, 84)[0] == 2040
    assert struct.unpack_from("<I", patched, 2048 + 2)[0] == 2000
    assert struct.unpack_from(">I", patched, 2048 + 6)[0] == 2000
    assert struct.unpack_from("<I", patched, 2048 + 10)[0] == 74000
    assert struct.unpack_from(">I", patched, 2048 + 14)[0] == 74000


def test_msc_hooks_and_us_font_sanitizer() -> None:
    def make_msc(code_bytes: bytes, data_bytes: bytes) -> bytes:
        hdr = [0] * 16
        hdr[0] = 0x200
        hdr[1] = 1
        hdr[3] = 1
        c_pad = code_bytes + b"\x00" * (-len(code_bytes) % 16)
        d_pad = data_bytes + b"\x00" * (-len(data_bytes) % 16)
        hdr[4] = len(c_pad) // 16
        hdr[5] = len(d_pad) // 16
        ev = b"EVNT" + struct.pack("<4H", 0x0C, 1, 0, 1) + struct.pack("<4H", 0, 0, 0, 0)
        ev += b"\x00" * (-len(ev) % 16)
        return struct.pack("<16H", *hdr) + ev + c_pad + d_pad

    # 1. Test CA_02_U Nahash boat hook
    data = b"DUMMY\x00SM_00_U\x00"
    sm_off = data.find(b"SM_00_U\x00")
    boat = (
        b"\x0c\x90\x01\x06\x1b\x50\x01\x02"
        + b"\x15"
        + struct.pack("<H", sm_off)
        + b"\x06\x0c\x90\x01\x1b\x45\x06\x03"
        + b"\x90\xb4\x2f"
    )
    raw_ca02 = make_msc(b"\x00" * 16 + boat + b"\x99", data)
    hooked = msc.hook_ca02_nahash(raw_ca02)
    m = msc.MscFile(hooked)
    assert b"KS_00_U\x00" in m.data
    assert m.code[16] == 0x90  # jmp trampoline
    assert b"\x0a\x2a\xa6\x01\x91" in m.code  # DC flag check

    # 2. Test ND_04_A Deeper Neam hook
    nd_data = b"ABC\x00ND_20_U\x00"
    nd_off = nd_data.find(b"ND_20_U\x00")
    raw_nd = make_msc(b"\x15" + struct.pack("<H", nd_off) + b"\x99", nd_data)
    m_nd = msc.MscFile(msc.hook_nd04a_deeper_neam(raw_nd))
    assert b"ND_11_U\x00" in m_nd.data
    assert b"ND_20_U\x00" not in m_nd.data

    # 2b. ND_20_U exit to ND_10_U, and the party's entry position moved to the DC's far side
    x, old_y, z = (struct.pack("<f", v) for v in (-20.0, -120.25, 70.0))
    ex_data = b"AB\x00ND_04_A\x00"
    ex_off = ex_data.find(b"ND_04_A")
    ex_code = (b"\x0f" + x + b"\x0f" + old_y + b"\x0f" + z + b"\x8c" + x + old_y + z
               + b"\x15" + struct.pack("<H", ex_off) + b"\x08\x19\x0c\x07\x07\x0c\xdc\x05" + b"\x99")
    raw_ex = make_msc(ex_code, ex_data)
    m_ex = msc.MscFile(msc.hook_nd20u_deeper_neam_exit(raw_ex))
    new_y = struct.pack("<f", -20.25)
    assert b"ND_10_U\x00" in m_ex.data and old_y not in m_ex.code and m_ex.code.count(new_y) == 2
    assert b"\x07\x19\x0c\x07\x07\x0c\x20\x03" in m_ex.code
    assert msc.hook_nd20u_deeper_neam_exit(msc.hook_nd20u_deeper_neam_exit(raw_ex)) == msc.hook_nd20u_deeper_neam_exit(raw_ex)
    try:  # a third use of the old position means a different script: refused
        msc.hook_nd20u_deeper_neam_exit(make_msc(ex_code + b"\x0f" + old_y, ex_data))
        raise AssertionError("expected ValueError")
    except ValueError:
        pass

    # 3. Test Shift-JIS -> US-font ASCII sanitizer AND hash-keyed English translation override
    sjis = "ナハシュの神殿へ進む？$はい".encode("cp932")
    raw_dc = make_msc(b"\x15\x08\x00\x99", b"KS_00_U\x00" + sjis + b"\x00")
    clean, nloc = msc.sanitize_dc_msc_for_us_font(raw_dc)
    assert nloc == 1
    m_clean = msc.MscFile(clean)
    assert b"KS_00_U\x00" in m_clean.data
    assert all(b < 0x80 for b in m_clean.data), "No high-bit Shift-JIS bytes may remain"
    assert b"Nahash" in m_clean.data and b"Yes" in m_clean.data

    # 4. Test curated/cached English translation map + 40-col word wrap + control-token protection
    h16 = tr.string_hash(sjis)
    en_wrapped = tr.wrap_sh2_dialogue("Enter the ancient undersea temple of Nahash now? Press %i32 to continue.", max_cols=40)
    assert "%i32" in en_wrapped
    assert all(len(line) <= 40 for line in en_wrapped.split("$"))
    tr_msc, nloc2 = msc.sanitize_dc_msc_for_us_font(raw_dc, translations={h16: en_wrapped})
    assert nloc2 == 1
    m_tr = msc.MscFile(tr_msc)
    assert b"undersea temple" in m_tr.data and b"Nahash" in m_tr.data
    assert b"%i32" in m_tr.data
    assert all(b < 0x80 for b in m_tr.data)

    # 5. Idempotency: re-applying .MSC hooks on already-hooked scripts must succeed cleanly
    assert msc.hook_ca02_nahash(hooked) == hooked
    nd_hooked = msc.hook_nd04a_deeper_neam(raw_nd)
    assert msc.hook_nd04a_deeper_neam(nd_hooked) == nd_hooked


def test_field_bin_tailor_shifted_and_idempotent() -> None:
    import tempfile

    def build_synthetic_field_bin(base: int, tailor_va: int, is_dc: bool) -> bytes:
        total_len = (tailor_va - base) + 0x10000
        buf = bytearray(total_len)
        struct.pack_into("<3I", buf, 0, 0x336F574D, total_len, base)
        pos = tailor_va - base + 0x100
        # 130 struct offset loads (lw $v0, off($s0), rs=16 != 29)
        for i in range(130):
            imm = 0x14C + (i % 20) * 4 + (4 if is_dc else 0)
            w = (0x23 << 26) | (16 << 21) | (2 << 16) | imm
            struct.pack_into("<I", buf, pos, w)
            pos += 4
        # 6 TAILOR.DAT indices (addiu $a1, $zero, 25..30 vs 26..31)
        for i in range(6):
            imm = 25 + i + (1 if is_dc else 0)
            w = (0x2405 << 16) | imm
            struct.pack_into("<I", buf, pos, w)
            pos += 4
        # 2 dress loop bounds (slti $v0, $s1, 10 vs 11)
        for _ in range(2):
            imm = 11 if is_dc else 10
            w = (0x0A << 26) | (17 << 21) | (2 << 16) | imm
            struct.pack_into("<I", buf, pos, w)
            pos += 4
        return bytes(buf)

    # 1. Standard NTSC-U (0x533630) + JP DC (0x5354E0)
    us_fb = build_synthetic_field_bin(0x500000, 0x533630, is_dc=False)
    dc_fb = build_synthetic_field_bin(0x500000, 0x5354E0, is_dc=True)
    patched, stats = dc.patch_field_bin_tailor(us_fb, dc_fb, base_serial="SLUS_210.41")
    assert stats["field_offset_plus4"] == 130
    assert stats["tailor_index_plus1"] == 6
    assert stats["dress_loop_10_to_11"] == 2

    # 2. Idempotency: running again on already-patched FIELD.BIN must succeed with already_patched=1
    patched2, stats2 = dc.patch_field_bin_tailor(patched, dc_fb, base_serial="SLUS_210.41")
    assert stats2.get("already_patched") == 1
    assert patched2 == patched

    # 3. Shifted DC window (e.g., pre-patched English/UnDub DC ISO whose FIELD.BIN sits at US address 0x533630!)
    dc_us_addr_fb = build_synthetic_field_bin(0x500000, 0x533630, is_dc=True)
    patched3, stats3 = dc.patch_field_bin_tailor(us_fb, dc_us_addr_fb, base_serial="SLUS_210.41")
    assert stats3["field_offset_plus4"] == 130
    assert stats3["tailor_index_plus1"] == 6
    assert stats3["dress_loop_10_to_11"] == 2
    assert patched3 == patched

    # 3b. Issue #43: the dress code calls helpers past US 0x53B400. They carry the same two patterns (work field 360
    # -> 364, TAILOR.DAT index 25/26 -> 26/27) and must be patched too, also on a file an older upgrader patched only
    # up to 0x53B400.
    def build_with_helpers(base: int, tailor_va: int, dc_main: bool, dc_helpers: bool) -> bytes:
        buf = bytearray(build_synthetic_field_bin(base, tailor_va, is_dc=dc_main))
        pos = tailor_va - base + 0x7E00  # US 0x53B430: past the old window end, before 0x53BC00
        for _ in range(6):
            w = (0x23 << 26) | (2 << 21) | (3 << 16) | (364 if dc_helpers else 360)
            struct.pack_into("<I", buf, pos, w)
            pos += 4
        for i in range(4):
            w = (0x2405 << 16) | (25 + (i % 2) + (1 if dc_helpers else 0))
            struct.pack_into("<I", buf, pos, w)
            pos += 4
        return bytes(buf)

    us_h = build_with_helpers(0x500000, 0x533630, dc_main=False, dc_helpers=False)
    dc_h = build_with_helpers(0x500000, 0x5354E0, dc_main=True, dc_helpers=True)
    full, st_full = dc.patch_field_bin_tailor(us_h, dc_h, base_serial="SLUS_210.41")
    assert st_full["field_offset_plus4"] == 136 and st_full["tailor_index_plus1"] == 10, st_full
    helper_at = 0x533630 - 0x500000 + 0x7E00
    assert struct.unpack_from("<I", full, helper_at)[0] & 0xFFFF == 364
    assert struct.unpack_from("<I", full, helper_at + 24)[0] & 0xFFFF == 26

    half = build_with_helpers(0x500000, 0x533630, dc_main=True, dc_helpers=False)  # what the old upgrader left
    repaired, st_rep = dc.patch_field_bin_tailor(half, dc_h, base_serial="SLUS_210.41")
    assert st_rep.get("already_patched") == 1
    assert st_rep["field_offset_plus4"] == 6 and st_rep["tailor_index_plus1"] == 4, st_rep
    assert repaired == full
    again, st_again = dc.patch_field_bin_tailor(repaired, dc_h, base_serial="SLUS_210.41")
    assert st_again.get("already_patched") == 1 and again == repaired

    # 4. Already-32-entry TAILOR.DAT idempotency
    def make_td32() -> bytes:
        entries = [(b"mdl\x00", struct.pack("<4I", i, i, i, i)) for i in range(31)]
        n = 22
        offs = []
        pool = bytearray()
        for i in range(n):
            offs.append(len(pool))
            pool += b"\x00" if i == 21 else f"D{i}\x00".encode("ascii")
        entries.append((b"msg\x00", struct.pack("<H", n) + struct.pack(f"<{n}H", *offs) + bytes(pool)))
        first = (8 + 8 * len(entries) + 15) & ~15
        body = bytearray()
        eoffs = []
        for _, d in entries:
            eoffs.append(first + len(body))
            body += d + bytes(-len(d) % 16)
        hdr = bytearray(first)
        struct.pack_into("<II", hdr, 0, len(entries), first + len(body))
        for i, (t, _) in enumerate(entries):
            hdr[8 + 8 * i : 12 + 8 * i] = t
            struct.pack_into("<I", hdr, 12 + 8 * i, eoffs[i])
        return bytes(hdr) + bytes(body)

    td32 = make_td32()
    merged32 = dc.patch_tailor_dat(td32, td32)
    assert struct.unpack_from("<I", merged32, 0)[0] == 32
    assert dc.FOOL_COSTUME_DESC.encode("ascii") in merged32

    # 5. Installed base serial detection (US / PAL / DC)
    with tempfile.TemporaryDirectory() as td:
        os.makedirs(os.path.join(td, "layer0"))
        cnf = os.path.join(td, "layer0", "SYSTEM.CNF")
        for ser in ("SLUS_210.41", "SLES_820.30", "SLPS_732.14"):
            with open(cnf, "wb") as f:
                f.write(f"BOOT2 = cdrom0:\\{ser};1\r\nVER = 1.00\r\n".encode("ascii"))
            assert dc.detect_installed_covenant_serial(td) == ser


def test_dc_pack_v2_non_destructive_and_dual_crc() -> None:
    import tempfile
    import sh2_prepare_overlays as po

    def make_mwo3(vaddr: int, instr: int) -> bytes:
        blob = bytearray(0x200)
        struct.pack_into("<8I", blob, 0, 0x336F574D, 1, vaddr, 0x100, 0, 0, 0, 0)
        struct.pack_into("<I", blob, 0x80, 0x27BDFFE0)
        struct.pack_into("<I", blob, 0x84, instr)
        return bytes(blob)

    with tempfile.TemporaryDirectory() as tmp:
        game_dir = os.path.join(tmp, "sh2-covenant")
        d1 = os.path.join(game_dir, "disc1_files")
        l0 = os.path.join(d1, "layer0")
        dc_pack = os.path.join(game_dir, "dc_pack")
        os.makedirs(l0, exist_ok=True)
        os.makedirs(dc_pack, exist_ok=True)

        # Verify restore_legacy_us_baseline_if_present restores .us_orig cleanly
        orig_man = os.path.join(d1, "disc_manifest.tsv")
        with open(orig_man + ".us_orig", "w", encoding="utf-8") as f:
            f.write("# pristine US\nFILE\t0\t0\t0\tSYSTEM.CNF\tlayer0/SYSTEM.CNF\n")
            for fn in ("SLUS_210.41", "OPENING.BIN", "FIELD.BIN", "BATTLE.BIN"):
                f.write(f"FILE\t0\t0\t0\t{fn}\tlayer0/{fn}\n")
        with open(orig_man, "w", encoding="utf-8") as f:
            f.write("# mutated v1.1\n")
        assert dc.restore_legacy_us_baseline_if_present(d1) is True
        assert not os.path.exists(orig_man + ".us_orig")
        assert "# pristine US" in open(orig_man, "r", encoding="utf-8").read()

        # Verify non-US serials (SLPS_732.14 & SLPS_253.34) are rejected by US DC upgrader
        for bad_ser, expected_frag in (("SLPS_732.14", "already Japanese Director's Cut"), ("SLPS_253.34", "Japanese Original")):
            with open(os.path.join(l0, "SYSTEM.CNF"), "wb") as f:
                f.write(f"BOOT2 = cdrom0:\\{bad_ser};1\r\nVER = 1.00\r\n".encode("ascii"))
            try:
                dc.apply_dc_upgrade_to_virtual_discs(game_dir, "fake1.iso", None, edition="regular", allow_online_translate=False)
                raise AssertionError(f"Expected RuntimeError for {bad_ser}")
            except RuntimeError as exc:
                assert expected_frag in str(exc), f"Unexpected message for {bad_ser}: {exc}"

        # Verify dual-CRC FIELD.BIN in sh2_prepare_overlays.prepare() emits both vanilla & DC overlays
        with open(os.path.join(l0, "SYSTEM.CNF"), "wb") as f:
            f.write(b"BOOT2 = cdrom0:\\SLUS_210.41;1\r\nVER = 1.00\r\n")
        elf = bytearray(52)
        elf[0:4] = b"\x7fELF"
        elf[4:7] = b"\x01\x01\x01"
        struct.pack_into("<HHI", elf, 16, 2, 8, 1)
        struct.pack_into("<I", elf, 28, 52)
        struct.pack_into("<HHH", elf, 40, 52, 32, 0)
        with open(os.path.join(l0, "SLUS_210.41"), "wb") as f:
            f.write(elf)
        for ov, ins in (("OPENING.BIN", 0x00000000), ("FIELD.BIN", 0x2402000A), ("BATTLE.BIN", 0x00000000)):
            with open(os.path.join(l0, ov), "wb") as f:
                f.write(make_mwo3(0x0045C000, ins))
        with open(os.path.join(dc_pack, "FIELD_dc.bin"), "wb") as f:
            f.write(make_mwo3(0x0045C000, 0x2402000B))

        po.prepare(game_dir, d1)
        ov_bins = sorted(fn for fn in os.listdir(os.path.join(game_dir, "overlays")) if fn.endswith(".bin"))
        # OPENING/BATTLE share CRC (1), vanilla FIELD (1), DC FIELD (1) -> 3 distinct overlay blobs!
        assert len(ov_bins) == 3, f"Expected 3 distinct overlay blobs (dual-CRC FIELD), got: {ov_bins}"


def test_verified_writes_and_hash_list() -> None:
    import json
    import tempfile

    with tempfile.TemporaryDirectory() as tmp:
        root = os.path.join(tmp, "dc_pack")
        os.makedirs(os.path.join(root, "regular"))
        items = [("A/ONE.DAT", b"\x11" * 5), ("A/TWO.DAT", b"\x22" * 2048), ("B/THREE.DAT", b"\x33" * 2049)]
        pack = os.path.join(root, "regular", "dc_shared.bin")
        layout, sectors, sha = dc.write_verified_pack(pack, items)
        assert layout == [("A/ONE.DAT", 0, 5), ("A/TWO.DAT", 1, 2048), ("B/THREE.DAT", 2, 2049)], layout
        assert sectors == 4 and os.path.getsize(pack) == 4 * dc.SECTOR
        with open(pack, "rb") as f:
            raw = f.read()
        assert raw[2 * dc.SECTOR : 2 * dc.SECTOR + 2049] == b"\x33" * 2049
        assert not os.path.exists(pack + ".tmp")

        field = os.path.join(root, "FIELD_dc.bin")
        field_sha = dc.write_verified_file(field, b"field")
        dc.write_dc_hash_list(root, {
            "FIELD_dc.bin": {"sha256": field_sha, "size": 5},
            "regular/dc_shared.bin": {"sha256": sha, "size": len(raw)},
        })
        assert dc.verify_dc_pack_hashes(root) == []

        # A later run that only rebuilds one file keeps the other entries, and drops files that are gone
        dc.write_dc_hash_list(root, {"undub/dc_shared.bin": {"sha256": "0" * 64, "size": 1}})
        with open(os.path.join(root, dc.DC_HASH_LIST), "r", encoding="utf-8") as f:
            listed = json.load(f)["files"]
        assert sorted(listed) == ["FIELD_dc.bin", "regular/dc_shared.bin"], listed

        # One flipped byte, then a missing file, are both reported
        with open(pack, "r+b") as f:
            f.seek(dc.SECTOR)
            f.write(b"\x00")
        assert dc.verify_dc_pack_hashes(root) == ["regular/dc_shared.bin"]
        os.remove(field)
        assert dc.verify_dc_pack_hashes(root) == ["FIELD_dc.bin", "regular/dc_shared.bin"]


def test_pcms_codec_and_resampled_swap() -> None:
    import math
    import sh2_pcms as pc

    # A 1 kHz tone at 44.1 kHz survives encode -> decode with little loss, and keeps its pitch through 44.1 -> 48 kHz.
    n = 44100 // 4
    tone = [int(12000 * math.sin(2 * math.pi * 1000 * i / 44100)) for i in range(n)]
    adpcm = pc.encode(tone)
    assert len(adpcm) % 16 == 0 and all(adpcm[i + 1] == pc.FLAG for i in range(0, len(adpcm), 16))
    back = pc.decode(adpcm)[:n]
    noise = sum((a - b) ** 2 for a, b in zip(tone, back))
    snr = 10 * math.log10(sum(a * a for a in tone) / max(1, noise))
    assert snr > 30, f"ADPCM round trip SNR {snr:.1f} dB"
    up = pc.resample(back, 48000 // 4)
    crossings = sum(1 for i in range(1, len(up)) if (up[i - 1] < 0) != (up[i] < 0))
    assert abs(crossings - 500) <= 2, f"1 kHz tone over 0.25 s should cross zero ~500 times, got {crossings}"

    # Channels alternate block by block
    left, right = bytes(range(16)) * 3, bytes(range(16, 32)) * 3
    joined = pc.join_channels(left, right)
    assert joined[:32] == bytes(range(32)) and pc.split_channels(joined) == (left, right)

    # Keeps true timing: a longer source is trimmed to the slot, a shorter one is not stretched
    src = pc.join_channels(adpcm, adpcm)
    out = pc.convert_stereo(src, 44100, 48000, 16 * 100, workers=1)
    assert len(out) == 2 * 16 * 100
    out = pc.convert_stereo(src, 44100, 48000, 16 * 100000, workers=1)
    want_blocks = ((len(adpcm) // 16) * 28 * 48000 // 44100 + 27) // 28
    assert len(out) == 2 * 16 * want_blocks, (len(out), want_blocks)


def test_resampled_lsd_swap() -> None:
    import math
    import sh2_pcms as pc

    def make_lsd(rate: int, pcms_payload: bytes, per_ch: int) -> bytes:
        hdr = bytearray(0x40)
        hdr[0:4] = b"LSDH"
        t0 = bytearray(64)
        t0[0:4] = b"PCMS"
        struct.pack_into("<HH", t0, 0x10, 4, 2)
        struct.pack_into("<II", t0, 0x24, (rate << 16) | 2, per_ch)
        half = len(pcms_payload) // 2
        p1 = struct.pack("<4I", 0, 0, half // 16, 0) + pcms_payload[:half]
        p2 = struct.pack("<4I", 0, 1, half // 16, 0) + pcms_payload[half:]
        return bytes(hdr + t0 + p1 + p2 + struct.pack("<4I", 0xFFFFFFFF, 0, 0, 0))

    jp = pc.encode([int(9000 * math.sin(2 * math.pi * 440 * i / 44100)) for i in range(2800)])
    us = make_lsd(48000, b"\x11" * (2 * 16 * 110), 16 * 110)
    dc_lsd = make_lsd(44100, pc.join_channels(jp, jp), len(jp))
    kept, st = dc.swap_lsd_pcms_audio(us, dc_lsd)
    assert st == "skipped_rate" and kept == us
    out, st = dc.swap_lsd_pcms_audio(us, dc_lsd, resample=True, workers=1)
    assert st == "resampled" and len(out) == len(us)
    assert out[:0x80] == us[:0x80], "track header (rate, length) stays the US one"
    assert b"\x11" * 32 not in out, "English audio is gone"


def test_undub_subtitle_retiming() -> None:
    import sh2_dc_subtitles as sub

    def make_lsd(times, pcms: bytes = b"\x11" * 64) -> bytes:
        hdr = bytearray(0x40)
        hdr[0:4] = b"LSDH"
        t0 = bytearray(32)
        t0[0:4] = b"SBTD"
        struct.pack_into("<HH", t0, 0x10, 2, 0)
        t1 = bytearray(64)
        t1[0:4] = b"PCMS"
        struct.pack_into("<HH", t1, 0x10, 4, 2)
        struct.pack_into("<II", t1, 0x24, (48000 << 16) | 2, len(pcms) // 2)
        sb = bytearray(0x20 + 0x20 * len(times))
        struct.pack_into("<H", sb, 0, len(times))
        struct.pack_into("<I", sb, 0x14, 0x20)
        for i, (s, e) in enumerate(times):
            sb[0x20 + 0x20 * i : 0x34 + 0x20 * i] = bytes([0x40 + i]) * 0x14  # stands in for the text offsets
            struct.pack_into("<ff", sb, 0x34 + 0x20 * i, s, e)
        sb += bytes(-len(sb) % 16)
        p0 = struct.pack("<4I", 0, 0, len(sb) // 16, 0) + bytes(sb)
        p1 = struct.pack("<4I", 1, 0, len(pcms) // 16, 0) + pcms
        return bytes(hdr + t0 + t1 + p0 + p1 + struct.pack("<4I", 0xFFFFFFFF, 0, 0, 0))

    def close(a, b) -> bool:
        return len(a) == len(b) and all(abs(x[0] - y[0]) < 0.02 and abs(x[1] - y[1]) < 0.02 for x, y in zip(a, b))

    # Same line count, the Japanese lines a little later or earlier: each English line takes its Japanese time.
    us = [(2.0, 4.0), (6.0, 9.0), (12.0, 14.0)]
    jp = [(2.0, 4.5), (7.5, 10.0), (11.0, 13.5)]
    assert close(sub.retime(us, jp), jp)
    # Same count but one line split in the DC and two joined later (seen in N120): the split pair is covered by one
    # English line, the joined line is shared by two English lines by their lengths.
    us = [(10.0, 13.0), (20.0, 22.0), (22.5, 26.5), (30.0, 32.0)]
    jp = [(10.0, 11.5), (11.8, 13.0), (20.2, 26.2), (30.0, 32.0)]
    assert close(sub.retime(us, jp), [(10.0, 13.0), (20.2, 22.2), (22.2, 26.2), (30.0, 32.0)])
    # An English line with no Japanese line moves with its neighbour and never overlaps the next line.
    us = [(5.0, 7.0), (30.0, 39.5), (40.0, 42.0)]
    jp = [(8.0, 10.0), (41.0, 43.0)]
    assert close(sub.retime(us, jp), [(8.0, 10.0), (33.0, 41.0), (41.0, 43.0)])
    # Tables that do not line up keep the US times.
    assert sub.retime([(1.0, 2.0), (50.0, 51.0), (90.0, 91.0)], [(200.0, 201.0)]) is None

    # Whole files: the voice swap keeps US times, the retime then moves only the time floats.
    us_t = [(2.0, 4.0), (6.0, 9.0)]
    dc_t = [(2.5, 4.5), (6.0, 8.0)]
    us_lsd = make_lsd(us_t)
    dc_lsd = make_lsd(dc_t, b"\x22" * 64)
    swapped, st = dc.swap_lsd_pcms_audio(us_lsd, dc_lsd)
    assert st == "swapped" and sub.read_times(swapped) == us_t
    out, st = sub.retime_lsd(swapped, dc_lsd)
    assert st == "retimed" and len(out) == len(swapped)
    assert sub.read_times(out) == dc_t
    diff = [i for i in range(len(out)) if out[i] != swapped[i]]
    table = sub._table(out)[0]
    assert all((i - table) % 0x20 >= 0x14 and (i - table) % 0x20 < 0x1C for i in diff), "only start/end floats change"
    assert sub.retime_lsd(out, dc_lsd)[1] == "same"
    assert sub.retime_lsd(swapped, b"LSDH" + bytes(0x3C))[1] == "no_sbtd"


def test_known_disc_hash_list() -> None:
    import sh2_dc_sources as src

    known = src.parse(
        "# c\nTABLE\tdc1\t" + "ab" * 32 + "\nFILE\tLSD/N024.LSD\t" + src.short_hash(b"good") + "\tdc1,dc2\n"
    )
    assert known.tables == {"ab" * 32: "dc1"}
    assert known.files["dc2"]["LSD/N024.LSD"] == src.short_hash(b"good")
    shipped = src.load()
    assert shipped is not None and sorted(set(shipped.tables.values())) == ["dc1", "dc2", "us1", "us2"]
    assert len(shipped.files["dc1"]) > 4000

    r = object.__new__(dc.DiscReader)
    r.path = "x.iso"
    r.known_disc = "dc1"
    r._known_files = known.files["dc1"]
    assert r._check_known("lsd/n024.lsd", b"good") == b"good"
    assert r._check_known("LSD/OTHER.LSD", b"anything") == b"anything"
    try:
        r._check_known("LSD/N024.LSD", b"bad")
        raise AssertionError("a changed file must be refused")
    except IOError as exc:
        assert "bad dump" in str(exc)


def test_graft_dc_block_into_us_script() -> None:
    import sh2_dc_graft as gr

    def script(code: bytes, data: bytes, events) -> bytes:
        code += bytes(-len(code) % 16) + bytes(16)  # zero tail: static variables live here
        data += bytes(-len(data) % 16)
        hdr = bytearray(0x20)
        hdr[1] = 2
        struct.pack_into("<HHH", hdr, 6, 2, len(code) // 16, len(data) // 16)
        struct.pack_into("<HHH", hdr, 0x0C, 0, 0, 0xFFFF)
        evnt = bytearray(32)
        struct.pack_into("<IHHHH", evnt, 0, 0x544E5645, 0x0C, 2, 0, len(events))
        for i, (eid, fn) in enumerate(events):
            struct.pack_into("<IHH", evnt, 0x0C + 8 * i, eid, 0, fn)
        return bytes(hdr + evnt + code + data)

    # US: setFlag 1; setFlag 2; ret.   DC: the same with "clrFlag 7; show line" between, and an extra event 9.
    us_code = b"\x00\x00" + b"\x0a\x01\xa4\x01" + b"\x0a\x02\xa4\x01" + b"\x99"
    dc_code = (b"\x00\x00" + b"\x0a\x01\xa4\x01" + b"\x0a\x07\xa5\x01" + b"\x15\x02\x00\xc2\x10\x01"
               + b"\x0a\x02\xa4\x01" + b"\x99")
    ev9 = len(dc_code)
    dc_code += b"\x00\x00" + b"\x0a\x09\xa4\x01" + b"\x99"
    jp = "\u30c6\u30b9\u30c8".encode("cp932")
    us = script(us_code, b"A\x00", [])
    dc_raw = script(dc_code, b"A\x00" + jp + b"\x00", [(9, ev9)])

    out, log = gr.graft_map(dc_raw, us, [("block", 6), ("event", 0, 9)], lambda raw: b"Test line")
    g = gr.Script(out)
    gr.check_script(g)

    def trace(s, ip):  # follow the start function through unconditional jumps
        toks = []
        while True:
            op, ln = s.insns[ip]
            if op == 0x90:
                ip = struct.unpack_from("<H", s.code, ip + 1)[0]
                continue
            toks.append(s.cstr(struct.unpack_from("<H", s.code, ip + 1)[0]) if op == 0x15 else s.code[ip:ip + ln])
            if op == 0x99:
                return toks
            ip += ln

    got = trace(g, g.start + 2)
    want = [b"\x0a\x01", b"\xa4\x01", b"\x0a\x07", b"\xa5\x01", b"Test line", b"\xc2\x10\x01", b"\x0a\x02", b"\xa4\x01", b"\x99"]
    assert got == want, got
    assert [(k, i) for k, i, _ in g.events] == [(0, 9)]
    assert trace(g, g.events[0][2] + 2) == [b"\x0a\x09", b"\xa4\x01", b"\x99"]
    us_s = gr.Script(us)
    assert g.code[len(us_s.code) - 16 : len(us_s.code)] == bytes(16), "the US zero tail stays where it was"

    # replace_event runs the DC's version of an event; a translated menu choice keeps its indent (two spaces for
    # every full-width one) while official US text is used as is
    us4 = script(b"\x00\x00" + b"\x0a\x01\xa4\x01" + b"\x99", b"A\x00", [(4, 0)])
    choice = b"\x81\x40\x81\x40" + jp
    dc4 = script(b"\x00\x00" + b"\x15\x02\x00\xc2\x10\x01" + b"\x0a\x01\xa4\x01" + b"\x99", b"A\x00" + choice + b"\x00",
                 [(4, 0)])
    out, log = gr.graft_map(dc4, us4, [("replace_event", 0, 4)], lambda raw: b" Play it")
    g = gr.Script(out)
    gr.check_script(g)
    assert [(k, i) for k, i, _ in g.events] == [(0, 4)] and g.events[0][2] != 0, log
    assert trace(g, g.events[0][2] + 2) == [b"    Play it", b"\xc2\x10\x01", b"\x0a\x01", b"\xa4\x01", b"\x99"]

    # A new event that calls a DC-only helper: the helper is copied, its static in the DC's zero tail gets a fresh
    # copy after the US code, an "obtained" ending gets fixed text and a line of full-width spaces stays spaces.
    got_jp = "\u3092\u624b\u306b\u5165\u308c\u305f\u3002".encode("cp932")
    data5 = b"A\x00" + got_jp + b"\x00" + b"\x81\x40\x00"
    ev5 = 3
    helper = ev5 + 2 + 4 + 3 * 6 + 1
    dc5_code = b"\x00\x00\x99"  # start
    dc5_code += (b"\x00\x00" + b"\x1b" + struct.pack("<H", helper) + b"\x00"
                 + b"\x15\x00\x00\xc2\x10\x01"
                 + b"\x15" + struct.pack("<H", 2) + b"\xc2\x10\x01"
                 + b"\x15" + struct.pack("<H", 3 + len(got_jp)) + b"\xc2\x10\x01" + b"\x99")
    assert len(dc5_code) == helper
    tail = (helper + 9 + 15) & ~15  # the helper is 9 bytes; script() pads the code to 16 and adds the zero tail
    dc5_code += b"\x00\x00" + b"\x16" + struct.pack("<H", tail + 4) + b"\x24\x01" + b"\x99"
    dc5 = script(dc5_code, data5, [(5, ev5)])
    us5 = script(b"\x00\x00\x99", b"A\x00", [])
    out, log = gr.graft_map(dc5, us5, [("event", 0, 5)], lambda raw: b"NOT USED")
    g = gr.Script(out)
    gr.check_script(g)
    assert any("static variables" in line for line in log), log
    (_, _, f5), = g.events
    new_helper = struct.unpack_from("<H", g.code, f5 + 3)[0]
    static = struct.unpack_from("<H", g.code, new_helper + 3)[0]
    us5_len = len(gr.Script(us5).code)
    assert static >= us5_len and static % 16 == 4 and g.code[static : static + 4] == bytes(4), (hex(static), log)
    assert trace(g, f5 + 6) == [b"A", b"\xc2\x10\x01", b" obtained.", b"\xc2\x10\x01", b"  ", b"\xc2\x10\x01",
                                b"\x99"], trace(g, f5 + 6)

    # Two new events (issue #48: the second one was written over the first). The US list is full, so it grows and the
    # code moves with it; the US event keeps its function.
    us6 = script(b"\x00\x00\x99" + b"\x00\x00" + b"\x0a\x05\xa4\x01" + b"\x99", b"A\x00", [(1, 0), (2, 3)])
    ev3, ev4 = 10, 17
    dc6 = script(b"\x00\x00\x99" + b"\x00\x00" + b"\x0a\x05\xa4\x01" + b"\x99"
                 + b"\x00\x00" + b"\x0a\x03\xa4\x01" + b"\x99" + b"\x00\x00" + b"\x0a\x04\xa4\x01" + b"\x99",
                 b"A\x00", [(3, ev3), (4, ev4)])
    out, log = gr.graft_map(dc6, us6, [("event", 0, 3), ("event", 0, 4)], lambda raw: b"NOT USED")
    g = gr.Script(out)
    gr.check_script(g)
    assert [(k, i) for k, i, _ in g.events] == [(0, 1), (0, 2), (0, 3), (0, 4)], (g.events, log)
    assert g.dir_units == 3 and g.code0 == gr.Script(us6).code0 + 16
    assert [trace(g, f + 2) for _, _, f in g.events[1:]] == [[bytes([0x0A, n]), b"\xa4\x01", b"\x99"] for n in (5, 3, 4)]

    # A block that is not there is refused, and nothing is written
    try:
        gr.graft_map(dc_raw, us, [("block", 0x7)], lambda raw: b"x")
        raise AssertionError("expected GraftError")
    except gr.GraftError:
        pass


def test_menu_data_editing() -> None:
    import sh2_dc_menudata as md

    def chunk(ty, pc, recs, pool, last=False):
        stride = 4 * pc + 4
        body = b"".join(struct.pack("<%dI" % pc, *ptrs) + tail for ptrs, tail in recs) + pool
        size = 16 + len(body)
        size += -size % 16
        head = struct.pack("<HBBHHII", ty, pc, 0, 0, stride, len(recs), 0 if last else size)
        return (head + body).ljust(size, b"\0")

    # chunk 5: two records (text pointer, then a 4-byte tail), pool "A\0B\0"; chunk 9 after it: one record
    rec_end = 16 + 2 * 8
    c5 = chunk(5, 1, [([rec_end], b"\x00\x00\x00\x00"), ([rec_end + 2], b"\x01\x00\x00\x00")], b"A\0B\0")
    c9 = chunk(9, 1, [([16 + 8], b"\x09\x00\x00\x00")], b"Z\0", last=True)
    mdt = c5 + c9
    table = struct.pack("<HBBHHII", 1, 0, 0, 0, 12, 14, 0)
    off = 16 + 14 * 12
    rows = b"".join(struct.pack("<III", off + 0 if i == 13 else 0, i, len(mdt) if i == 13 else 0) for i in range(14))
    raw = table + rows + mdt
    db = md.MenuDb(raw)
    assert db.text(5, 1, 0) == b"B" and db.text(9, 0, 0) == b"Z"
    db.rebuild(5, [0, md.NewRecord([b"New"], b"\x07\x00\x00\x00"), 1], overrides={2: {0: b"A"}})
    out = md.MenuDb(db.build())
    assert [out.text(5, i, 0) for i in range(3)] == [b"A", b"New", b"A"], "old, new and shared strings"
    assert out.text(9, 0, 0) == b"Z", "the next chunk is untouched"
    assert out.chunk(5)[4] % 16 == len(c5) % 16, "later chunks keep their alignment"
    assert struct.unpack_from("<I", out.raw, 16 + 12 * 13 + 8)[0] == len(out.mdt), "the attachment size follows"

    # 18-byte names and note tables
    names = bytearray(b"One".ljust(18, b"\0") + b"\0" * 4)
    assert md.add_name18(names, "Two") == 1 and md.name18(names, 1) == b"Two" and len(names) == 36
    notes = bytearray(struct.pack("<I", 4) + b"first\0\0\0")
    assert md.add_note(notes, "second") == 1
    o = struct.unpack_from("<2I", notes, 0)
    assert md._cstr(notes, o[0]) == b"first" and md._cstr(notes, o[1]) == b"second"

    # fitting text: wrap, end at a whole sentence, else at a word with "..."
    assert md.fit("one two three", 7, 2) == "one two$three"
    assert md.fit("Short one. Then a much longer second sentence.", 12, 1) == "Short one."
    assert md.fit("aaaa bbbb cccc dddd", 9, 1) == "aaaa ..."

    # the DC monsters' Library text is whole: nothing is cut to fit its box
    assert sorted(md.LIBRARY_EN) == list(md.DC_MONSTERS)
    for mid, (note, text) in md.LIBRARY_EN.items():
        assert md.fit(note, 56, 1) == note, mid
        assert md.fit(text, 24, 7).replace("$", " ") == text, mid
        assert all(0x20 <= ord(c) < 0x7F for c in note + text), mid

    # a text database that does not end the file is refused
    try:
        md.MenuDb(raw + b"x")
        raise AssertionError("expected MenuDataError")
    except md.MenuDataError:
        pass


def test_personal_titles() -> None:
    import sh2_dc_titles as tt

    # the CSM1 palette order undoes itself
    words = list(range(256))
    assert tt._csm1(tt._csm1(words)) == words and tt._csm1(words)[8] == 16

    # a few colors keep their exact values; too many are cut down to 256 with clear pixels on entry 0
    few = [[0, 0x80FFFFFF, 0x80101010]]
    pal, idx = tt.quantize(few)
    assert pal[0] == 0 and [pal[i] for i in idx] == [0, 0x80FFFFFF, 0x80101010]
    many = [[(0x80 << 24) | (v * 37 % 0x1000000) for v in range(300)]]
    pal, idx = tt.quantize(many)
    assert len(pal) == 256 and max(idx) <= 255 and min(idx) >= 1

    # a plate with two bright bars and a dark outline: a word made of them keeps both bars and the outline
    def plate(img):
        w, h = len(img[0]), len(img)
        pal = sorted({c for row in img for c in row})
        pix = bytes(pal.index(c) for row in img for c in row)
        return struct.pack("<HHBBBBII", w, h, 8, 0, 0, 0, 16, 16 + w * h) + pix + struct.pack(
            "<256I", *tt._csm1(pal + [0] * (256 - len(pal))))

    white, dark = 0x80F0F0F0, 0x80080808
    src = [[0] * 128 for _ in range(32)]
    for x0 in (10, 20):
        for y in range(5, 24):
            for x in range(x0 - 2, x0 + 5):
                src[y][x] = dark
        for y in range(6, 23):
            for x in range(x0, x0 + 3):
                src[y][x] = white
    raw = plate(src)
    assert tt._pixels(raw) == src, "pixels read back through the palette"
    img = tt.compose([(("f", (0,)), (0,), 1, 0), " ", (("f", (0,)), (1,), None, 0)], {("f", (0,)): src},
                     tt._outline_model([src]))
    bright = sorted({x for row in img for x, c in enumerate(row) if c == white})
    assert bright[0] == tt.LEFT and len(bright) == 6 and bright[3] == tt.LEFT + 10 + tt.SPACE, bright
    assert img[14][tt.LEFT - 1] == dark and img[0][100] == 0, "outline rebuilt next to the letters only"
    assert tt._pixels(tt.encode(raw, img)) == img

    # nested attachments, and the page list rewritten in the bytes the Japanese names used
    recs = 20
    a_size = 16 + recs * 12
    strings_at = a_size + 16 + 12
    jp = [(t[0].encode("cp932"), t[1].encode("cp932")) for t in (tt.PAGES[18], tt.PAGES[19])]
    pool = b"x\0" + b"".join(n + b"\0" + d + b"\0" for n, d in jp)
    attach_at = strings_at + len(pool) + 8
    attach_at += -attach_at % 16
    ptrs, at = [], strings_at + 2
    for n, d in jp:
        ptrs.append((at, at + len(n) + 1))
        at += len(n) + len(d) + 2
    a = struct.pack("<HBBHHII", 1, 2, 0, 0, 12, recs, a_size) + b"".join(
        struct.pack("<III", *(ptrs[i - 18] if i >= 18 else (strings_at, strings_at)), 0) for i in range(recs))
    inner = struct.pack("<HBBHHII", 12, 1, 0, 0, 12, 1, 0) + struct.pack("<III", 32, 7, len(raw))
    inner += bytes(32 - len(inner)) + raw
    b = a + struct.pack("<HBBHHII", 12, 1, 0, 0, 12, 1, 0) + struct.pack("<III", attach_at, 5, len(inner))
    b = bytearray((b + pool).ljust(attach_at, b"\0") + inner)
    assert tt._plate(bytes(b), (0, 0))[1] == raw
    tt._page_list(b)
    names = [bytes(b[p : b.index(b"\0", p)]) for i in (18, 19) for p in struct.unpack_from("<II", b, 16 + i * 12)]
    assert names == [tt.PAGES[18][2].encode(), tt.PAGES[18][3].encode(), tt.PAGES[19][2].encode(),
                     tt.PAGES[19][3].encode()], names
    assert tt._plate(bytes(b), (0, 0))[1] == raw, "the attachment did not move"
    try:
        tt._page_list(b)
        raise AssertionError("expected TitleError on a second run")
    except tt.TitleError:
        pass

    # plates that are not the US release's are left alone
    files = {p: bytes(b) for p in tt.SOURCE_FILES}
    out, done, skipped = tt.build(files)
    assert out == {} and done == [] and len(skipped) == 2, (done, skipped)


def test_world_map_names() -> None:
    import sh2_dc_worldmap as wm

    def names_sec(strings) -> bytes:
        pool, starts = b"", []
        for t in strings:
            starts.append(len(pool))
            pool += t + b"\x00"
        out = struct.pack("<I", len(strings)) + struct.pack("<%dH" % (len(strings) - 1), *starts[1:]) + pool
        return out + bytes(-len(out) % 16)

    def wmap(strings) -> bytes:
        secs = [bytes([i]) * 32 for i in range(11)] + [names_sec(strings), b"\xee" * 48]
        tags = [b"tex\x00"] * 9 + [b"fnt\x00", b"msg\x00", b"msg\x00", b"tex\x00"]
        head = bytearray(8 + 8 * len(secs))
        head += bytes(-len(head) % 16)
        body = b""
        for i, sec in enumerate(secs):
            struct.pack_into("<4sI", head, 8 + 8 * i, tags[i], len(head) + len(body))
            body += sec
        struct.pack_into("<II", head, 0, len(secs), len(head) + len(body))
        return bytes(head + body)

    us_names = [b"Place %d" % i if i % 2 == 0 else b"" for i in range(90)]
    us = wmap(us_names)
    dc = wmap([b"\x82\xa0"] * 92)
    out = wm.add_location_names(us, dc)
    assert wm.location_names(out) == wm.location_names(us) + [b"Sea of Woods"]
    assert out.endswith(b"\xee" * 48) and struct.unpack_from("<I", out, 4)[0] == len(out)
    assert wm.add_location_names(out, dc) == out, "running it again changes nothing"
    for bad_us, bad_dc in ((wmap(us_names[:88]), dc), (us, wmap([b"x"] * 90))):
        try:
            wm.add_location_names(bad_us, bad_dc)
            raise AssertionError("expected WorldMapError")
        except wm.WorldMapError:
            pass

    entry = lambda name: name.ljust(8, b"\x00") + struct.pack("<HHH", 1, 2, 0)
    wm.check_location_table(b"pad" + entry(b"IF_11_U") + entry(b"JU_01_U") + b"end")
    try:
        wm.check_location_table(b"pad" + entry(b"IF_11_U") + b"end")
        raise AssertionError("expected WorldMapError")
    except wm.WorldMapError:
        pass


def test_save_names() -> None:
    import sh2_dc_savelist as sl

    def save_list(recs) -> bytes:
        pool, body = b"\x00", b""
        for place, text in recs:
            body += struct.pack("<II", 16 + 8 * len(recs) + len(pool), place)
            pool += text + b"\x00"
        out = struct.pack("<HBBHHII", 47, 1, 0, 0, 8, len(recs), 0) + body + pool
        return out + bytes(-len(out) % 8)

    places = list(range(87)) + list(range(257, 260))
    us = save_list([(i, b"Place %d" % i) for i in places])
    dc_places = list(range(91)) + list(range(257, 260))
    dc_list = save_list([(i, b"\x82\xa0") for i in dc_places])
    out = sl.add_save_names(us, dc_list)
    got = sl.names(out)
    assert [i for i, _t in got] == dc_places, "the new places sit where the DC has them"
    assert [n for n in got if n[0] not in sl.NEW_NAMES] == sl.names(us), "every US name stays"
    assert {i: t.decode() for i, t in got if i in sl.NEW_NAMES} == sl.NEW_NAMES
    assert all(len(t) <= 32 for t in sl.NEW_NAMES.values()), "no longer than the longest US name"
    assert sl.add_save_names(out, dc_list) == out, "running it again changes nothing"
    wrong = save_list([(i, b"x") for i in places])
    for bad_us, bad_dc in ((us, wrong), (us[:16] + b"\xff\xff\0\0" + us[20:], dc_list), (b"\x01" + us[1:], dc_list), (us[:8], dc_list)):
        try:
            sl.add_save_names(bad_us, bad_dc)
            raise AssertionError("expected SaveListError")
        except sl.SaveListError:
            pass


if __name__ == "__main__":
    test_pkf_key_roundtrip()
    test_pkf_tree_insert_and_serialize()
    test_tailor_dat_splice()
    test_us_font_tilde()
    test_ks00_caption_fits()
    test_sse_bank_id_preserve()
    test_lsdh_pcms_swap_and_sbtd_graft()
    test_iso_meta_patch()
    test_msc_hooks_and_us_font_sanitizer()
    test_field_bin_tailor_shifted_and_idempotent()
    test_dc_pack_v2_non_destructive_and_dual_crc()
    test_verified_writes_and_hash_list()
    test_pcms_codec_and_resampled_swap()
    test_resampled_lsd_swap()
    test_undub_subtitle_retiming()
    test_known_disc_hash_list()
    test_graft_dc_block_into_us_script()
    test_menu_data_editing()
    test_personal_titles()
    test_world_map_names()
    test_save_names()
    print("sh2_dc_test: ALL 21 TESTS PASSED")

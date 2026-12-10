#!/usr/bin/env python3
# Written by NFG.
"""Regression test for engine/nfg_texconv.exe (PCSX2 .dds/.png -> Nocturne pack converter)."""

from __future__ import annotations

import argparse
import json
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path


def write_rgba_png(path: Path, w: int, h: int, pixels: bytes) -> None:
    def chunk(tag: bytes, data: bytes) -> bytes:
        crc = zlib.crc32(tag + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)

    raw = bytearray()
    stride = w * 4
    for y in range(h):
        raw.append(0)
        raw.extend(pixels[y * stride : (y + 1) * stride])
    ihdr = struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(bytes(raw))) + chunk(b"IEND", b"")
    path.write_bytes(png)


def write_dx10_rgba8_dds(path: Path, w: int, h: int, pixels: bytes) -> None:
    hdr = bytearray(148)
    struct.pack_into("<IIIIII", hdr, 0, 0x20534444, 124, 0x1007, h, w, w * 4)
    struct.pack_into("<III", hdr, 76, 32, 0x4, 0x30315844)  # DX10
    struct.pack_into("<IIII", hdr, 128, 28, 3, 0, 1)  # DXGI_FORMAT_R8G8B8A8_UNORM
    path.write_bytes(bytes(hdr) + pixels)


def make_gradient(w: int, h: int, flip_y: bool = False) -> bytes:
    buf = bytearray(w * h * 4)
    for y in range(h):
        sy = (h - 1 - y) if flip_y else y
        for x in range(w):
            off = (y * w + x) * 4
            buf[off + 0] = (x * 255) // max(1, w - 1)
            buf[off + 1] = (sy * 255) // max(1, h - 1)
            buf[off + 2] = 180 if (x < w // 2) else 40
            buf[off + 3] = 255
    return bytes(buf)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--texconv", required=True, help="Path to nfg_texconv.exe")
    args = ap.parse_args()
    exe = Path(args.texconv)
    assert exe.is_file(), f"Missing {exe}"

    tmp = Path(tempfile.mkdtemp(prefix="nocturne_texconv_test_"))
    try:
        ref_dir = tmp / "ref"
        in_dir = tmp / "pcsx2_pack"
        out_dir = tmp / "out_pack"
        ref_dir.mkdir()
        in_dir.mkdir()

        # Reference 32x32 Nocturne texture
        ref_px = make_gradient(32, 32, flip_y=False)
        write_rgba_png(ref_dir / "1122334455667788_aabbccddeeff0011_32x32.png", 32, 32, ref_px)

        # 1) PCSX2 2x upscaled (64x64) .dds matching reference
        pcsx2_px = make_gradient(64, 64, flip_y=False)
        write_dx10_rgba8_dds(in_dir / "deadbeefcafebabe-0011223344556677-00004c53.dds", 64, 64, pcsx2_px)

        # 2) Direct Nocturne-named .dds pass-through
        write_dx10_rgba8_dds(in_dir / "9988776655443322_0000000000000000_16x16.dds", 16, 16, make_gradient(16, 16))

        # 3) Unmatched random solid yellow texture
        write_dx10_rgba8_dds(in_dir / "1234567890abcdef-0000000000000000-00004c53.dds", 32, 32, bytes([255, 255, 0, 255]) * (32 * 32))

        proc = subprocess.run(
            [str(exe), "--input", str(in_dir), "--ref", str(ref_dir), "--output", str(out_dir), "--json"],
            capture_output=True, text=True, check=True,
        )
        res = json.loads(proc.stdout.strip())
        assert res["total"] == 3, res
        assert res["direct"] == 1, res
        assert res["matched"] == 1, res
        assert res["unmatched"] == 1, res
        assert res["decode_errors"] == 0, res
        # Output filename MUST carry original PS2 reference dimensions (32x32) so runtime
        # TexPackManager::resolve_or_enqueue validates orig_w/orig_h, while pixel payload stays 64x64.
        conv_dds = out_dir / "1122334455667788_aabbccddeeff0011_32x32.dds"
        assert conv_dds.is_file(), f"expected {conv_dds.name}, found: {[p.name for p in out_dir.iterdir()]}"
        dds_hdr = conv_dds.read_bytes()[:20]
        dds_h, dds_w = struct.unpack_from("<II", dds_hdr, 12)
        assert (dds_w, dds_h) == (64, 64), f"expected 64x64 HD payload inside DDS, got {dds_w}x{dds_h}"
        assert (out_dir / "9988776655443322_0000000000000000_16x16.dds").is_file()
        assert (out_dir / "conversion_report.txt").is_file()
        print("texconv_test: ALL PASSED", res)
        return 0
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())

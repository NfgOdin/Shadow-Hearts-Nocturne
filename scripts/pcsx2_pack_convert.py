#!/usr/bin/env python3
# Written by NFG.
"""Shadow Hearts: Nocturne — PCSX2 (.dds/.png) Texture Pack Converter.

Converts an existing PCSX2 HD texture pack (or already-hashed Nocturne .dds pack)
into a ready-to-toggle Nocturne texture pack inside games/<slug>/texture_packs/<PackName>/.

Workflow:
  1. Ensures the game's original reference PKB textures are extracted once into
     games/<slug>/dumps/pkb_textures/ (reusing existing dumps if already extracted).
  2. Runs the native multi-threaded C++20 converter (`engine/nfg_texconv.exe`),
     which decodes RGBA8/BGRA8/BC1/BC2/BC3/BC4/BC5/BC7 .dds and .png files, matches
     them against the game's original PKB textures (with aspect-ratio + Y-flip checks),
     and losslessly copies matched .dds/.png files with Nocturne's exact hash filenames.
"""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
from pathlib import Path

for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass

REPO_ROOT = Path(__file__).resolve().parent.parent

GAME_EXTRACTORS = {
    "sh1": "sh1_extract_pkb.py",
    "sh2-covenant": "sh2_extract_pkb.py",
    "sh3-ftnw": "sh3_extract_pkb.py",
}


def sanitize_pack_name(name: str) -> str:
    s = re.sub(r'[<>:"/\\|?*]+', "_", (name or "").strip()).strip(". ")
    return s or "Converted_PCSX2_Pack"


def find_texconv_exe(install_dir: Path) -> Path | None:
    candidates = [
        install_dir / "engine" / "nfg_texconv.exe",
        REPO_ROOT / "engine" / "nfg_texconv.exe",
        REPO_ROOT / "build" / "engine" / "nfg_texconv.exe",
    ]
    for c in candidates:
        if c.is_file():
            return c
    return None


def ensure_reference_pkb_dump(install_dir: Path, game_slug: str, progress_cb=None) -> Path:
    game_dir = install_dir / "games" / game_slug
    ref_dir = game_dir / "dumps" / "pkb_textures"
    existing_pngs = list(ref_dir.rglob("*.png")) if ref_dir.is_dir() else []
    if len(existing_pngs) >= 20:
        if progress_cb:
            progress_cb(f"[1/3] Reusing {len(existing_pngs)} indexed reference textures in {ref_dir.name}/")
        return ref_dir

    extractor_name = GAME_EXTRACTORS.get(game_slug)
    if not extractor_name:
        return ref_dir
    extractor = REPO_ROOT / "scripts" / extractor_name
    if not extractor.is_file():
        return ref_dir

    layer0_primary: Path | None = None
    layer0_disc2: Path | None = None
    for sub in ("disc_files", "disc1_files"):
        cand = game_dir / sub / "layer0"
        if cand.is_dir():
            layer0_primary = cand
            break
    cand2 = game_dir / "disc2_files" / "layer0"
    if cand2.is_dir():
        layer0_disc2 = cand2
    if layer0_primary is None:
        return ref_dir

    ref_dir.mkdir(parents=True, exist_ok=True)
    if progress_cb:
        progress_cb(f"[1/3] Extracting original {game_slug} reference textures (one-time)...")
    cmd = [sys.executable, str(extractor), "--disc", str(layer0_primary), "--extract-tex", str(ref_dir)]
    if game_slug == "sh2-covenant" and layer0_disc2 is not None:
        cmd += ["--disc2", str(layer0_disc2)]
    proc = subprocess.run(cmd, cwd=str(REPO_ROOT), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf-8", errors="replace")
    if proc.returncode != 0 and progress_cb:
        tail = (proc.stdout or "").strip().splitlines()[-3:]
        progress_cb(f"[warn] Reference extractor returned {proc.returncode}: {' | '.join(tail)}")
    return ref_dir


def convert_pcsx2_pack(
    install_dir: Path,
    game_slug: str,
    input_dir: Path,
    pack_name: str | None = None,
    threshold: float = 18.0,
    jobs: int = 0,
    progress_cb=None,
) -> tuple[bool, str]:
    if not input_dir.is_dir():
        return False, f"Input pack folder not found: {input_dir}"

    texconv = find_texconv_exe(install_dir)
    if not texconv:
        return False, "Native converter binary (engine/nfg_texconv.exe) not found. Please rebuild/update the shared engine."

    out_name = sanitize_pack_name(pack_name or input_dir.name)
    out_dir = install_dir / "games" / game_slug / "texture_packs" / out_name
    out_dir.mkdir(parents=True, exist_ok=True)

    ref_dir = ensure_reference_pkb_dump(install_dir, game_slug, progress_cb=progress_cb)
    cmd = [
        str(texconv),
        "--input", str(input_dir),
        "--output", str(out_dir),
        "--threshold", f"{threshold:.2f}",
    ]
    if ref_dir.is_dir():
        cmd += ["--ref", str(ref_dir)]
    if jobs > 0:
        cmd += ["--jobs", str(jobs)]

    last_line = ""
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf-8", errors="replace")
    assert proc.stdout is not None
    for raw in proc.stdout:
        line = raw.strip()
        if not line:
            continue
        last_line = line
        if progress_cb:
            progress_cb(line)
        else:
            print(line, flush=True)
    rc = proc.wait()
    if rc != 0:
        return False, f"Converter failed (exit {rc}): {last_line}"
    return True, last_line or f"Converted pack saved to {out_dir}"


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Convert a PCSX2 (.dds/.png) HD texture pack for Shadow Hearts: Nocturne.")
    ap.add_argument("--install-dir", default=str(REPO_ROOT), help="Nocturne install folder")
    ap.add_argument("--game", required=True, choices=["koudelka", "sh1", "sh2-covenant", "sh3-ftnw"], help="Target game slug")
    ap.add_argument("--input", required=True, help="Source PCSX2 texture pack folder containing .dds or .png files")
    ap.add_argument("--name", default="", help="Output pack folder name under games/<slug>/texture_packs/")
    ap.add_argument("--threshold", type=float, default=18.0, help="Max RGBA L1 match threshold (default: 18.0)")
    ap.add_argument("--jobs", type=int, default=0, help="Worker thread count (0 = auto)")
    args = ap.parse_args(argv)

    ok, msg = convert_pcsx2_pack(
        Path(args.install_dir).resolve(),
        args.game,
        Path(args.input).resolve(),
        pack_name=args.name or None,
        threshold=args.threshold,
        jobs=args.jobs,
    )
    if not ok:
        print(f"ERROR: {msg}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

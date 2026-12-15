#!/usr/bin/env python3
# Written by NFG.
"""
Bootstrap official NVIDIA RTX SDKs into third_party/nvidia/ (gitignored).

Downloads and extracts:
  1. NVIDIA Streamline SDK v2.14.16 (headers + signed x64 interposer/DLSS/Reflex DLLs)
  2. NVIDIA NRD (RayTracingDenoiser) v4.18.0 (headers + HLSL denoising shaders)
  3. NVIDIA RTXDI v3.2.0 (headers + ReSTIR direct-illumination HLSL shaders)
  4. NVIDIA RTXMU v1.4 (DXR BLAS suballocation & compaction utility for 4 GB VRAM GPUs)
  5. NVIDIA RTX Remix Runtime remix-1.6.1 x64 (Remix C API + full path-tracing runtime)
"""

from __future__ import annotations

import argparse
import os
import shutil
import sys
import tempfile
import urllib.request
import zipfile
from pathlib import Path

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
if hasattr(sys.stderr, "reconfigure"):
    sys.stderr.reconfigure(encoding="utf-8", errors="replace")

REPO_ROOT = Path(__file__).resolve().parent.parent
NVIDIA_DIR = REPO_ROOT / "third_party" / "nvidia"

SDKS = [
    {
        "id": "streamline",
        "name": "NVIDIA Streamline SDK",
        "version": "v2.14.16",
        "url": "https://github.com/NVIDIAGameWorks/Streamline/releases/download/v2.14.16/streamline-sdk-v2.14.16.zip",
        "strip_top_dir": False,
    },
    {
        "id": "nrd",
        "name": "NVIDIA NRD (Real-Time Denoisers)",
        "version": "v4.18.0",
        "url": "https://github.com/NVIDIAGameWorks/RayTracingDenoiser/archive/refs/tags/v4.18.0.zip",
        "strip_top_dir": True,
    },
    {
        "id": "rtxdi",
        "name": "NVIDIA RTXDI (ReSTIR Direct Illumination)",
        "version": "v3.2.0",
        "url": "https://github.com/NVIDIAGameWorks/RTXDI/archive/refs/tags/v3.2.0.zip",
        "strip_top_dir": True,
    },
    {
        "id": "rtxmu",
        "name": "NVIDIA RTXMU (DXR BLAS Compaction & Memory Utility)",
        "version": "v1.4",
        "url": "https://github.com/NVIDIAGameWorks/RTXMU/archive/refs/tags/v1.4.zip",
        "strip_top_dir": True,
    },
    {
        "id": "rtx_remix",
        "name": "NVIDIA RTX Remix Runtime (x64 Release)",
        "version": "remix-1.6.1",
        "url": "https://github.com/NVIDIAGameWorks/rtx-remix/releases/download/remix-1.6.1/rtx-remix-for-x64-games-release-remix-1.6.1.zip",
        "strip_top_dir": False,
    },
]


def download_with_progress(url: str, dest: Path, label: str) -> None:
    req = urllib.request.Request(url, headers={"User-Agent": "NFG-RTX-SDK-Bootstrap/1.0"})
    with urllib.request.urlopen(req, timeout=120) as resp:
        total = int(resp.headers.get("Content-Length") or 0)
        done = 0
        chunk_size = 256 * 1024
        with open(dest, "wb") as out:
            while True:
                chunk = resp.read(chunk_size)
                if not chunk:
                    break
                out.write(chunk)
                done += len(chunk)
                if total > 0:
                    pct = min(100.0, (done * 100.0) / total)
                    mb_done = done / (1024 * 1024)
                    mb_total = total / (1024 * 1024)
                    bar_w = 24
                    filled = int((pct / 100.0) * bar_w)
                    bar = "#" * filled + "-" * (bar_w - filled)
                    sys.stdout.write(
                        f"\r  [{bar}] {pct:5.1f}% ({mb_done:5.1f}/{mb_total:5.1f} MiB) {label}"
                    )
                    sys.stdout.flush()
                else:
                    mb_done = done / (1024 * 1024)
                    sys.stdout.write(f"\r  Downloaded {mb_done:5.1f} MiB {label}")
                    sys.stdout.flush()
    sys.stdout.write("\n")
    sys.stdout.flush()


def extract_zip(zip_path: Path, target_dir: Path, strip_top_dir: bool) -> None:
    if target_dir.exists():
        shutil.rmtree(target_dir)
    target_dir.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(zip_path, "r") as zf:
        if not strip_top_dir:
            zf.extractall(target_dir)
            return
        members = zf.infolist()
        top_prefix = None
        for m in members:
            parts = Path(m.filename).parts
            if parts:
                top_prefix = parts[0]
                break
        for m in members:
            parts = Path(m.filename).parts
            if not parts:
                continue
            if top_prefix and parts[0] == top_prefix:
                rel_parts = parts[1:]
            else:
                rel_parts = parts
            if not rel_parts:
                continue
            out_path = target_dir.joinpath(*rel_parts)
            if m.is_dir():
                out_path.mkdir(parents=True, exist_ok=True)
            else:
                out_path.parent.mkdir(parents=True, exist_ok=True)
                with zf.open(m, "r") as src, open(out_path, "wb") as dst:
                    shutil.copyfileobj(src, dst)


def install_sdk(sdk: dict, idx: int, total: int, force: bool) -> None:
    target_dir = NVIDIA_DIR / sdk["id"]
    marker = target_dir / ".installed_version"
    version = sdk["version"]
    print(f"[{idx}/{total}] {sdk['name']} ({version})")
    if not force and marker.exists() and marker.read_text(encoding="utf-8").strip() == version:
        print(f"  Already installed at {target_dir}")
        return

    NVIDIA_DIR.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=f"nocturne_{sdk['id']}_") as tmp:
        zip_path = Path(tmp) / f"{sdk['id']}.zip"
        download_with_progress(sdk["url"], zip_path, f"{sdk['id']} {version}")
        print(f"  Extracting to {target_dir} ...")
        extract_zip(zip_path, target_dir, sdk["strip_top_dir"])
        marker.write_text(version + "\n", encoding="utf-8")
        print(f"  Installed {sdk['name']} {version} OK.")


def main() -> int:
    parser = argparse.ArgumentParser(description="Fetch NVIDIA RTX SDKs into third_party/nvidia/")
    parser.add_argument("--force", action="store_true", help="Re-download and overwrite existing SDKs")
    parser.add_argument(
        "--only",
        choices=[s["id"] for s in SDKS],
        nargs="+",
        help="Install only specific SDK(s)",
    )
    args = parser.parse_args()

    selected = [s for s in SDKS if not args.only or s["id"] in args.only]
    print(f"NFG-RTX SDK Bootstrap -> {NVIDIA_DIR}")
    for i, sdk in enumerate(selected, 1):
        install_sdk(sdk, i, len(selected), args.force)
    print("All requested NVIDIA RTX SDKs are ready.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

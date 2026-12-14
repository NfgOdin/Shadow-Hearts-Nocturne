#!/usr/bin/env python3
# Written by NFG.
"""Optional xdelta3 / VCDIFF patcher helper for fan translations in Shadow Hearts: Nocturne.

Applies a user-supplied `.xdelta` / `.xdelta3` / `.vcdiff` patch to a clean disc image
into a temporary patched ISO (never modifying the user's original clean ISO), so builders
can unpack, bit-for-bit verify, and statically recompile fan-translated discs cleanly.
"""
from __future__ import annotations

import os
import shutil
import subprocess
import sys
import urllib.request
import zipfile

SUPPORTED_PATCH_EXTS = (".xdelta", ".xdelta3", ".vcdiff")
XDELTA3_WIN_URL = "https://github.com/jmacd/xdelta-gpl/releases/download/v3.1.0/xdelta3-3.1.0-x86_64.exe.zip"


def find_xdelta3(repo_root: str) -> str | None:
    exe_names = ("xdelta3.exe", "xdelta3-3.1.0-x86_64.exe", "xdelta3") if os.name == "nt" else ("xdelta3",)
    search_dirs = [
        os.path.join(repo_root, "third_party", "xdelta3"),
        os.path.join(repo_root, "tools", "portable", "xdelta3"),
    ]
    for d in search_dirs:
        for name in exe_names:
            cand = os.path.join(d, name)
            if os.path.isfile(cand):
                return cand
    for name in ("xdelta3", "xdelta3.exe"):
        found = shutil.which(name)
        if found:
            return found
    return None


def ensure_xdelta3(repo_root: str) -> str:
    found = find_xdelta3(repo_root)
    if found:
        return found
    if os.name != "nt":
        raise RuntimeError(
            "xdelta3 not found on PATH. Install xdelta3 (e.g. `apt install xdelta3` / `brew install xdelta`) "
            "or pre-patch your ISO externally and pass the patched ISO directly."
        )
    target_dir = os.path.join(repo_root, "third_party", "xdelta3")
    os.makedirs(target_dir, exist_ok=True)
    zip_path = os.path.join(target_dir, "xdelta3.zip")
    out_exe = os.path.join(target_dir, "xdelta3.exe")
    print("  Downloading portable xdelta3 (v3.1.0) into third_party/xdelta3/...")
    try:
        req = urllib.request.Request(XDELTA3_WIN_URL, headers={"User-Agent": "Shadow-Hearts-Nocturne/1.0"})
        with urllib.request.urlopen(req, timeout=30) as resp, open(zip_path, "wb") as f:
            shutil.copyfileobj(resp, f)
        with zipfile.ZipFile(zip_path, "r") as zf:
            exe_member = next((m for m in zf.namelist() if m.lower().endswith(".exe")), None)
            if not exe_member:
                raise RuntimeError("No .exe found inside xdelta3 zip archive")
            tmp_exe = out_exe + ".tmp"
            with zf.open(exe_member) as src, open(tmp_exe, "wb") as dst:
                shutil.copyfileobj(src, dst)
            os.replace(tmp_exe, out_exe)
    except Exception as exc:
        raise RuntimeError(
            f"Could not download xdelta3 ({exc}). Place xdelta3.exe in third_party/xdelta3/ "
            "or pre-patch your ISO with Delta Patcher and pass the patched ISO directly."
        ) from exc
    finally:
        if os.path.exists(zip_path):
            try:
                os.remove(zip_path)
            except OSError:
                pass
    if not os.path.isfile(out_exe):
        raise RuntimeError(f"Expected xdelta3 binary not found after extraction: {out_exe}")
    return out_exe


def apply_xdelta_patch(src_iso: str, patch_path: str, dst_iso: str, repo_root: str) -> str:
    """Apply an xdelta3 patch non-destructively from `src_iso` + `patch_path` -> `dst_iso`."""
    patch_path = patch_path.strip().strip('"').strip("'")
    if not os.path.isfile(patch_path):
        raise RuntimeError(f"Translation patch file not found: {patch_path}")
    ext = os.path.splitext(patch_path)[1].lower()
    if ext not in SUPPORTED_PATCH_EXTS:
        raise RuntimeError(
            f"Unsupported patch format '{ext}' ({os.path.basename(patch_path)}). "
            "Nocturne's built-in patcher supports .xdelta / .xdelta3 / .vcdiff files only. "
            "For .ppf / .bps / custom patchers, apply the patch to your ISO externally first and pass the patched ISO directly."
        )
    if not os.path.isfile(src_iso):
        raise RuntimeError(f"Source disc image not found for patching: {src_iso}")

    if os.path.abspath(src_iso) == os.path.abspath(dst_iso):
        raise RuntimeError("Output patched ISO path cannot be the same as the source ISO path.")
    xdelta3 = ensure_xdelta3(repo_root)
    os.makedirs(os.path.dirname(os.path.abspath(dst_iso)), exist_ok=True)
    if os.path.exists(dst_iso):
        try:
            os.remove(dst_iso)
        except OSError:
            pass

    print(f"  Applying xdelta3 patch {os.path.basename(patch_path)} -> {os.path.basename(dst_iso)} ...")
    proc = subprocess.run(
        [xdelta3, "-d", "-f", "-s", src_iso, patch_path, dst_iso],
        capture_output=True,
        text=True,
    )
    if proc.returncode != 0 or not os.path.isfile(dst_iso):
        if os.path.exists(dst_iso):
            try:
                os.remove(dst_iso)
            except OSError:
                pass
        detail = (proc.stderr or proc.stdout or "").strip()
        if "XD3_INVALID_INPUT" in detail or "checksum" in detail.lower() or "mismatch" in detail.lower():
            raise RuntimeError(
                f"xdelta3 patch failed ({os.path.basename(patch_path)}): your source ISO does not match what this patch expects "
                f"(checksum/region mismatch).\n"
                f"  Check that you have a clean Redump ISO of the exact region (NTSC-U vs PAL) required by the translation.\n"
                f"  xdelta3 output: {detail}"
            )
        raise RuntimeError(
            f"xdelta3 failed (exit code {proc.returncode}) while applying {os.path.basename(patch_path)}: {detail or 'unknown error'}"
        )
    return dst_iso


if __name__ == "__main__":
    if len(sys.argv) != 4:
        print("usage: xdelta_patch.py <source.iso> <patch.xdelta> <output.iso>", file=sys.stderr)
        raise SystemExit(2)
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    apply_xdelta_patch(sys.argv[1], sys.argv[2], sys.argv[3], root)
    print(f"Patched ISO written to {sys.argv[3]}")

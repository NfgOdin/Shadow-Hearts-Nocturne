# Written by NFG.
"""Cheats parser, validator & exporter for Nocturne Mod Studio (PS2 .pnach + PS1 GameShark .txt/.cht)."""

from __future__ import annotations

import os
import re
from pathlib import Path

VALID_SLUGS = {"koudelka", "sh1", "sh2-covenant", "sh3-ftnw"}


def sanitize_cheat_filename(name: str, fmt: str) -> str:
    base = re.sub(r'[<>:"/\\|?*]+', "_", (name or "").strip()).strip(". ")
    if not base:
        base = "custom_cheats"
    ext = ".txt" if fmt == "ps1_txt" else ".pnach"
    if not base.lower().endswith((".pnach", ".txt", ".cht")):
        base += ext
    return base


def _is_static_code_addr(addr: int, is_ps1: bool) -> bool:
    if is_ps1:
        off = addr & 0x001FFFFF
        return 0x00010000 <= off < 0x000E0000
    off = addr & 0x01FFFFFF
    # SH1/SH2/SH3 verified save/cash/party RAM lives in 0x00100000..0x00103FFF
    return 0x00104000 <= off < 0x00400000


def validate_cheat_text(text: str, fmt: str = "pnach") -> dict:
    """Validate PS2 .pnach or PS1 GameShark .txt cheat text and report op counts + code-patch warnings."""
    is_ps1 = (fmt == "ps1_txt")
    errors: list[str] = []
    warnings: list[str] = []
    sections: list[str] = []
    op_count = 0
    code_patch_count = 0

    for lineno, raw in enumerate((text or "").splitlines(), 1):
        line = raw.split("//", 1)[0].strip()
        if not line or line.startswith(";"):
            continue
        if line.startswith("[") and line.endswith("]") and len(line) > 2:
            sections.append(line[1:-1].strip())
            continue
        if line.startswith("#") or line.startswith('"'):
            if is_ps1:
                sections.append(line.lstrip('#"').rstrip('"').strip())
            continue

        if not is_ps1:
            low = line.lower()
            if low.startswith(("author=", "description=", "comment=", "gametitle=")):
                continue
            if not (low.startswith("patch=") or low.startswith("patch =")):
                errors.append(f"Line {lineno}: unrecognized directive '{line[:40]}'")
                continue
            parts = [p.strip() for p in line.split("=", 1)[1].split(",")]
            if len(parts) < 5:
                errors.append(f"Line {lineno}: expected 5 comma-separated fields in patch=...")
                continue
            try:
                addr = int(parts[2], 16)
                int(parts[4], 16)
            except ValueError:
                errors.append(f"Line {lineno}: invalid hex address or value")
                continue
            wtype = parts[3].lower()
            if wtype not in ("byte", "short", "word", "double", "extended"):
                errors.append(f"Line {lineno}: unsupported width '{parts[3]}'")
                continue
            op_count += 1
            cmd = (addr >> 24) & 0xFF
            if wtype != "extended" or cmd in (0x00, 0x10, 0x20, 0x40):
                if _is_static_code_addr(addr, False):
                    code_patch_count += 1
                    warnings.append(
                        f"Line {lineno}: address 0x{addr & 0x01FFFFFF:08X} targets static .text code "
                        "(RAM/data cheats work live; main-ELF code patches may need build-time --pnach)."
                    )
        else:
            norm = line.replace("+", " ")
            toks = norm.split()
            if len(toks) < 2:
                errors.append(f"Line {lineno}: expected 'XXXXXXXX YYYY' GameShark pair")
                continue
            try:
                addr = int(toks[0], 16)
                int(toks[1], 16)
            except ValueError:
                errors.append(f"Line {lineno}: invalid hex GameShark code '{line[:32]}'")
                continue
            code = (addr >> 24) & 0xFF
            if code not in (0x30, 0x50, 0x80, 0xD0, 0xD1, 0xD2, 0xD3, 0xE0, 0xE1, 0xE2, 0xE3):
                warnings.append(f"Line {lineno}: uncommon PS1 GameShark prefix 0x{code:02X}")
            op_count += 1
            if code in (0x30, 0x80) and _is_static_code_addr(addr, True):
                code_patch_count += 1
                warnings.append(
                    f"Line {lineno}: address 0x{addr & 0x001FFFFF:06X} targets PS1 .text code."
                )

    if op_count == 0 and not errors:
        errors.append("No valid cheat operations found.")

    return {
        "ok": len(errors) == 0,
        "op_count": op_count,
        "sections": sections,
        "code_patch_count": code_patch_count,
        "errors": errors,
        "warnings": warnings[:20],
    }


def list_game_cheats(install_dir: str, game_slug: str) -> list[dict]:
    if game_slug not in VALID_SLUGS:
        return []
    cdir = Path(install_dir) / "games" / game_slug / "cheats"
    if not cdir.is_dir():
        return []
    out: list[dict] = []
    for p in sorted(cdir.iterdir()):
        if not p.is_file():
            continue
        ext = p.suffix.lower()
        if ext not in (".pnach", ".txt", ".cht"):
            continue
        try:
            txt = p.read_text(encoding="utf-8", errors="replace")
        except OSError:
            continue
        fmt = "pnach" if ext == ".pnach" else "ps1_txt"
        val = validate_cheat_text(txt, fmt=fmt)
        out.append({
            "filename": p.name,
            "format": fmt,
            "sections": val["sections"] or [p.stem],
            "op_count": val["op_count"],
            "code_patch_count": val["code_patch_count"],
            "content": txt,
        })
    return out


def save_cheat_file(install_dir: str, game_slug: str, filename: str, content: str, fmt: str = "pnach") -> dict:
    if game_slug not in VALID_SLUGS:
        return {"ok": False, "error": f"Invalid game slug: {game_slug}"}
    val = validate_cheat_text(content, fmt=fmt)
    if not val["ok"]:
        return {"ok": False, "error": "; ".join(val["errors"]), "validation": val}
    fname = sanitize_cheat_filename(filename, fmt)
    cdir = Path(install_dir) / "games" / game_slug / "cheats"
    cdir.mkdir(parents=True, exist_ok=True)
    dst = cdir / fname
    dst.write_text(content.rstrip() + "\n", encoding="utf-8")
    return {
        "ok": True,
        "filename": fname,
        "path": str(dst),
        "message": f"Saved {fname} ({val['op_count']} op(s)) -> games/{game_slug}/cheats/",
        "validation": val,
    }

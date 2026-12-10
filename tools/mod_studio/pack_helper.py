# Written by NFG.
"""PCSX2 (.dds/.png) texture pack conversion bridge for Nocturne Mod Studio."""

from __future__ import annotations

import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent.parent


def run_pcsx2_pack_conversion(
    install_dir: str,
    game_slug: str,
    input_dir: str,
    pack_name: str = "",
    threshold: float = 18.0,
) -> dict:
    scripts_dir = str(REPO_ROOT / "scripts")
    if scripts_dir not in sys.path:
        sys.path.insert(0, scripts_dir)
    import pcsx2_pack_convert

    logs: list[str] = []
    ok, msg = pcsx2_pack_convert.convert_pcsx2_pack(
        Path(install_dir).resolve(),
        game_slug,
        Path(input_dir).resolve(),
        pack_name=pack_name.strip() or None,
        threshold=float(threshold),
        progress_cb=lambda ln: logs.append(ln),
    )
    return {"ok": ok, "message": msg, "logs": logs[-80:]}

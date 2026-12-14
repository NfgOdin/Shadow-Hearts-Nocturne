#!/usr/bin/env python3
# Written by NFG.
"""Unit tests for Wave 3 Mod Studio helpers (tools/mod_studio/cheats_helper.py)."""

from __future__ import annotations

import shutil
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO))

from tools.mod_studio.cheats_helper import list_game_cheats, save_cheat_file, validate_cheat_text


def main() -> int:
    # 1. Validate PS2 .pnach (RAM write + static .text warning)
    pnach = """
[Max Cash]
author=Tester
patch=1,EE,20500000,extended,000F423F
[Code Patch]
patch=1,EE,20112233,extended,00000000
"""
    v = validate_cheat_text(pnach, "pnach")
    assert v["ok"] and v["op_count"] == 2 and v["code_patch_count"] == 1 and len(v["sections"]) == 2, v

    # 2. Validate PS1 GameShark .txt
    gs = """
[Infinite HP]
801D1000 03E7
301D1002 0063
D01D1020 0005
801D1022 0777
"""
    vg = validate_cheat_text(gs, "ps1_txt")
    assert vg["ok"] and vg["op_count"] == 4 and vg["code_patch_count"] == 0, vg

    # 3. Reject invalid syntax
    vb = validate_cheat_text("not_a_cheat_line", "pnach")
    assert not vb["ok"] and vb["errors"], vb

    # 4. Save & list round-trip
    tmp = Path(tempfile.mkdtemp(prefix="nocturne_ms_test_"))
    try:
        r1 = save_cheat_file(str(tmp), "sh2-covenant", "test_pack", pnach, "pnach")
        assert r1["ok"] and r1["filename"] == "test_pack.pnach", r1
        r2 = save_cheat_file(str(tmp), "koudelka", "kdl_codes", gs, "ps1_txt")
        assert r2["ok"] and r2["filename"] == "kdl_codes.txt", r2
        l1 = list_game_cheats(str(tmp), "sh2-covenant")
        l2 = list_game_cheats(str(tmp), "koudelka")
        assert len(l1) == 1 and l1[0]["op_count"] == 2, l1
        assert len(l2) == 1 and l2[0]["op_count"] == 4, l2
        print("mod_studio_test: ALL PASSED")
        return 0
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())

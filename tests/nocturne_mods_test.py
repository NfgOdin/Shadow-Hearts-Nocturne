#!/usr/bin/env python3
# Written by NFG.
"""Unit tests for scripts/nocturne_mods.py and assets/mods/catalog.json."""
from __future__ import annotations

import json
import sys
import tempfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_ROOT / "scripts"))

import nocturne_mods as nm  # noqa: E402


def test_catalog_and_offline_install() -> None:
    cat_path = REPO_ROOT / "assets" / "mods" / "catalog.json"
    assert cat_path.is_file(), "assets/mods/catalog.json must exist"
    cat = json.loads(cat_path.read_text(encoding="utf-8"))
    assert len(cat.get("mods", [])) >= 3, "Expected at least 3 official mods in catalog"

    # Verify every catalog file exists in the repository
    for m in cat["mods"]:
        base = REPO_ROOT / m["repo_path"]
        for rel in m["files"]:
            assert (base / rel).is_file(), f"Missing catalog file: {base / rel}"

    # Path-traversal / Windows drive-letter guards
    for bad in ("../escape.lua", "C:evil.lua", "C:/evil.lua", "/etc/passwd"):
        try:
            nm._safe_rel_path(bad)
            raise AssertionError(f"Expected _safe_rel_path to reject {bad!r}")
        except ValueError:
            pass

    with tempfile.TemporaryDirectory(prefix="nocturne_mods_test_") as tmp:
        inst = Path(tmp)
        (inst / "games" / "koudelka").mkdir(parents=True)
        (inst / "games" / "koudelka" / "keys.ini").write_text("active_mods = \n", encoding="utf-8")

        # List Koudelka mods (should include the 3 official Koudelka catalog mods)
        listed = nm.list_catalog_mods(inst, "koudelka", "main", offline=True)
        assert listed["ok"] is True
        ids = {m["id"] for m in listed["mods"]}
        assert "nfg_model_overhauls" in ids
        assert "kdl_model_swap_template" not in ids, "the old Koudelka-only model mod left the catalog"
        # A catalog mod lists every file it ships, and never a character model
        assert not any(f.lower().endswith(".glb") for m in listed["mods"] for f in m["files"])

        # Installing the model mod, also over an older copy, leaves the player's own models and the old mod alone
        mods_dir = inst / "games" / "koudelka" / "mods"
        mine = [mods_dir / "NFG-ModelOverhauls" / "models" / "koudelka.glb", mods_dir / "KoudelkaModelSwap" / "models" / "koudelka.glb"]
        for f in mine:
            f.parent.mkdir(parents=True)
            f.write_bytes(b"my model")
            (f.parent.parent / "mod.json").write_text('{"id": "kdl_model_swap_template", "version": "1.0.0"}', encoding="utf-8")
        r0 = nm.install_catalog_mod(inst, "koudelka", "nfg_model_overhauls", "main", offline=True)
        assert r0["ok"] is True and r0["updated"] is True
        assert all(f.read_bytes() == b"my model" for f in mine)
        assert "kdl_nemeton_lantern" in ids
        assert "kdl_nocturne_durability" in ids

        # Install NemetonLantern -> goes to games/koudelka/mods/NemetonLantern
        r1 = nm.install_catalog_mod(inst, "koudelka", "kdl_nemeton_lantern", "main", offline=True)
        assert r1["ok"] is True
        lantern_dir = inst / "games" / "koudelka" / "mods" / "NemetonLantern"
        assert (lantern_dir / "mod.json").is_file()
        assert (lantern_dir / "scripts" / "nemeton_lantern.lua").is_file()

        # Install NocturneDurabilityMod -> goes to games/koudelka/mods/NocturneDurabilityMod
        r2 = nm.install_catalog_mod(inst, "koudelka", "kdl_nocturne_durability", "main", offline=True)
        assert r2["ok"] is True
        dur_mod = inst / "games" / "koudelka" / "mods" / "NocturneDurabilityMod"
        assert (dur_mod / "mod.json").is_file()
        assert (dur_mod / "scripts" / "nocturne_durability.lua").is_file()

        # Write user mod_config.ini and reinstall -> must preserve user config
        cfg = dur_mod / "mod_config.ini"
        cfg.write_text("low_durability_warn = 40\n", encoding="utf-8")
        r3 = nm.install_catalog_mod(inst, "koudelka", "kdl_nocturne_durability", "main", offline=True)
        assert r3["ok"] is True and r3["updated"] is True
        assert "low_durability_warn = 40" in cfg.read_text(encoding="utf-8")

        # Status now reports 'installed'
        listed2 = nm.list_catalog_mods(inst, "koudelka", "main", offline=True)
        by_id = {m["id"]: m for m in listed2["mods"]}
        assert by_id["kdl_nemeton_lantern"]["status"] == "installed"
        assert by_id["kdl_nocturne_durability"]["status"] == "installed"

    print("PASS: test_catalog_and_offline_install")


if __name__ == "__main__":
    test_catalog_and_offline_install()
    print("ALL NOCTURNE MODS CATALOG TESTS PASSED!")

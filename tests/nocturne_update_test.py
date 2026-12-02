#!/usr/bin/env python3
"""Regression tests for scripts/nocturne_update.py (bundled mod slug mapping & semver)."""

from __future__ import annotations

import json
import os
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "scripts"))

import nocturne_update as upd  # noqa: E402


def test_sync_bundled_mods_uses_slugs() -> None:
    with tempfile.TemporaryDirectory(prefix="nocturne_upd_test_") as td:
        install_dir = Path(td)
        # Verify slug mapping for SH2 (sh2 -> sh2-covenant) and SH3 (sh3 -> sh3-ftnw)
        slug_map = {g["id"]: g["slug"] for g in upd.setup.GAMES}
        assert slug_map["sh2"] == "sh2-covenant", f"unexpected sh2 slug: {slug_map['sh2']}"
        assert slug_map["sh3"] == "sh3-ftnw", f"unexpected sh3 slug: {slug_map['sh3']}"

        # Test public catalog mods across per-game dirs + shared dir (including legacy per-game sh2-covenant copy)
        tested: list[str] = []
        for gid in ("koudelka", "sh1", "sh2", "sh3"):
            slug = slug_map[gid]
            src_candidates = [ROOT / "assets" / "mods" / slug]
            if slug != gid:
                src_candidates.append(ROOT / "assets" / "mods" / gid)
            # Legacy per-game copies of public shared mods (e.g. JudgmentRingAssist under games/sh2-covenant/mods/)
            # are also upgraded via slug mapping.
            src_candidates.append(ROOT / "assets" / "mods" / "shared")
            found_for_game = False
            for src_root in src_candidates:
                if not src_root.is_dir():
                    continue
                for src_mod in sorted(src_root.iterdir()):
                    src_json = src_mod / "mod.json"
                    if not src_json.is_file():
                        continue
                    dst_mod = install_dir / "games" / slug / "mods" / src_mod.name
                    dst_mod.mkdir(parents=True, exist_ok=True)
                    # Write an older version (0.0.1) + user settings.json that MUST be preserved
                    (dst_mod / "mod.json").write_text(json.dumps({"name": src_mod.name, "version": "0.0.1"}), encoding="utf-8")
                    (dst_mod / "settings.json").write_text(json.dumps({"user_pref": 42}), encoding="utf-8")

                    upd.sync_bundled_mods(install_dir, [gid])

                    upgraded_meta = json.loads((dst_mod / "mod.json").read_text(encoding="utf-8"))
                    src_meta = json.loads(src_json.read_text(encoding="utf-8"))
                    assert upgraded_meta.get("version") == src_meta.get("version"), (
                        f"{gid}/{src_mod.name} was not upgraded under games/{slug}/mods/"
                    )
                    preserved = json.loads((dst_mod / "settings.json").read_text(encoding="utf-8"))
                    assert preserved == {"user_pref": 42}, "user settings.json was clobbered!"
                    tested.append(f"{slug}/{src_mod.name}")
                    found_for_game = True
                    break
                if found_for_game:
                    break

        assert any(t.startswith("sh2-covenant/") for t in tested), (
            f"expected sh2-covenant bundled mod to be tested, got: {tested}"
        )
        print(f"PASS: sync_bundled_mods upgraded {len(tested)} game(s) ({', '.join(tested)}) and preserved settings.json")


def test_sync_bundled_mods_prunes_staged_only() -> None:
    with tempfile.TemporaryDirectory(prefix="nocturne_prune_test_") as td:
        install_dir = Path(td)
        sh1_mods = install_dir / "games" / "sh1" / "mods"
        shared_mods = install_dir / "games" / "shared" / "mods"
        # Official staged mods -> must be pruned
        (sh1_mods / "ChronicleUnleashed").mkdir(parents=True)
        (sh1_mods / "ChronicleUnleashed" / "mod.json").write_text(
            json.dumps({"id": "sh1_chronicle_unleashed", "version": "2.0.0"}), encoding="utf-8"
        )
        (shared_mods / "CrimsonFlow").mkdir(parents=True)
        (shared_mods / "CrimsonFlow" / "mod.json").write_text(
            json.dumps({"id": "trilogy_crimson_flow", "version": "2.0.0"}), encoding="utf-8"
        )
        # Third-party mod sharing a folder name but with a custom ID -> must NOT be pruned
        (sh1_mods / "CrimsonFlow").mkdir(parents=True)
        (sh1_mods / "CrimsonFlow" / "mod.json").write_text(
            json.dumps({"id": "custom_third_party_mod", "version": "1.0.0"}), encoding="utf-8"
        )

        upd.sync_bundled_mods(install_dir, ["sh1"])

        assert not (sh1_mods / "ChronicleUnleashed").exists(), "staged ChronicleUnleashed was not pruned"
        assert not (shared_mods / "CrimsonFlow").exists(), "staged CrimsonFlow was not pruned"
        assert (sh1_mods / "CrimsonFlow").exists(), "custom third-party mod was wrongly pruned"
        print("PASS: sync_bundled_mods pruned staged official mods and preserved custom mods")


def test_parse_semver() -> None:
    assert upd._parse_semver("1.2.3") > upd._parse_semver("1.2.2")
    assert upd._parse_semver("2.0.0") > upd._parse_semver("1.9.9")
    assert upd._parse_semver("v1.10.0") > upd._parse_semver("v1.9.0")
    print("PASS: _parse_semver ordering verified")


def test_staged_update_apply_and_cleanup() -> None:
    with tempfile.TemporaryDirectory(prefix="nocturne_stage_test_") as td:
        root = Path(td)
        stage = root / "stage"
        extract = stage / "extract"
        install = root / "install"
        (extract / "engine").mkdir(parents=True)
        (extract / "assets" / "lang").mkdir(parents=True)
        (extract / "Shadow Hearts Nocturne.exe").write_bytes(b"NEW_LAUNCHER_BIN")
        (extract / "engine" / "nocturne_ps2.exe").write_bytes(b"NEW_PS2_BIN")
        (extract / "engine" / "nocturne_psx.exe").write_bytes(b"NEW_PSX_BIN")
        (extract / "assets" / "lang" / "en.json").write_text('{"ok": true}\n', encoding="utf-8")

        ok = upd._apply_staged_extract(str(extract), str(install))
        assert ok, "_apply_staged_extract returned False on valid staged directory"
        assert (install / "Shadow Hearts Nocturne.exe").read_bytes() == b"NEW_LAUNCHER_BIN"
        assert (install / "engine" / "nocturne_ps2.exe").read_bytes() == b"NEW_PS2_BIN"
        assert (install / "engine" / "nocturne_psx.exe").read_bytes() == b"NEW_PSX_BIN"
        assert (install / "assets" / "lang" / "en.json").read_text(encoding="utf-8") == '{"ok": true}\n'

        # Missing required binary must cleanly return False
        (extract / "engine" / "nocturne_psx.exe").unlink()
        assert not upd._apply_staged_extract(str(extract), str(install))
        print("PASS: _apply_staged_extract swaps binaries & lang packs and rejects incomplete archives")


if __name__ == "__main__":
    test_parse_semver()
    test_sync_bundled_mods_uses_slugs()
    test_sync_bundled_mods_prunes_staged_only()
    test_staged_update_apply_and_cleanup()
    print("ALL NOCTURNE UPDATER TESTS PASSED!")

#!/usr/bin/env python3
# Written by NFG.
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
        catalog = json.loads((ROOT / "assets" / "mods" / "catalog.json").read_text(encoding="utf-8"))
        public = {m["folder"] for m in catalog["mods"]}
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
                    if src_mod.name not in public or not src_json.is_file():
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
        (extract / "scripts").mkdir(parents=True)
        (extract / "Shadow Hearts Nocturne.exe").write_bytes(b"NEW_LAUNCHER_BIN")
        (extract / "engine" / "nfg_ps2.exe").write_bytes(b"NEW_PS2_BIN")
        (extract / "engine" / "nfg_psx.exe").write_bytes(b"NEW_PSX_BIN")
        (extract / "engine" / "nfg_texconv.exe").write_bytes(b"NEW_TEXCONV_BIN")
        (extract / "assets" / "lang" / "en.json").write_text('{"ok": true}\n', encoding="utf-8")
        (extract / "assets" / "credits.json").write_text('{"entries": []}\n', encoding="utf-8")
        (extract / "scripts" / "nocturne_update.py").write_text('# updated\n', encoding="utf-8")
        (extract / "engine" / "plugins").mkdir(parents=True)
        (extract / "engine" / "plugins" / "ai_bridge.dll").write_bytes(b"BRIDGE")
        (extract / "tools" / "ai_player" / "ai_player").mkdir(parents=True)
        (extract / "tools" / "ai_player" / "ai_player.cmd").write_text("@echo off\n", encoding="utf-8")
        (extract / "tools" / "ai_player" / "ai_player" / "battle.py").write_text("# battle\n", encoding="utf-8")

        # Seed legacy pre-rebrand executables to confirm they are pruned cleanly
        (install / "engine").mkdir(parents=True, exist_ok=True)
        (install / "engine" / "nocturne_ps2.exe").write_bytes(b"OLD_PS2")
        (install / "engine" / "nocturne_psx.exe").write_bytes(b"OLD_PSX")

        ok = upd._apply_staged_extract(str(extract), str(install))
        assert ok, "_apply_staged_extract returned False on valid staged directory"
        assert (install / "Shadow Hearts Nocturne.exe").read_bytes() == b"NEW_LAUNCHER_BIN"
        assert (install / "engine" / "nfg_ps2.exe").read_bytes() == b"NEW_PS2_BIN"
        assert (install / "engine" / "nfg_psx.exe").read_bytes() == b"NEW_PSX_BIN"
        assert (install / "engine" / "nfg_texconv.exe").read_bytes() == b"NEW_TEXCONV_BIN"
        assert not (install / "engine" / "nocturne_ps2.exe").exists(), "stale legacy nocturne_ps2.exe was not pruned"
        assert not (install / "engine" / "nocturne_psx.exe").exists(), "stale legacy nocturne_psx.exe was not pruned"
        assert (install / "assets" / "lang" / "en.json").read_text(encoding="utf-8") == '{"ok": true}\n'
        assert (install / "assets" / "credits.json").read_text(encoding="utf-8") == '{"entries": []}\n'
        assert (install / "scripts" / "nocturne_update.py").read_text(encoding="utf-8") == '# updated\n'
        assert (install / "engine" / "plugins" / "ai_bridge.dll").read_bytes() == b"BRIDGE"
        assert (install / "tools" / "ai_player" / "ai_player.cmd").is_file()
        assert (install / "tools" / "ai_player" / "ai_player" / "battle.py").read_text(encoding="utf-8") == "# battle\n"

        # Missing required binary must cleanly return False
        (extract / "engine" / "nfg_psx.exe").unlink()
        assert not upd._apply_staged_extract(str(extract), str(install))
        print("PASS: _apply_staged_extract swaps binaries & lang packs and rejects incomplete archives")


def test_prebuilt_matches_target_docs_only() -> None:
    import io
    from unittest import mock

    assert upd._is_engine_ignored_path("README.md")
    assert upd._is_engine_ignored_path("docs/PLAYABILITY.md")
    assert upd._is_engine_ignored_path("docs/notes.txt")
    assert not upd._is_engine_ignored_path("scripts/nocturne_update.py")
    assert not upd._is_engine_ignored_path("runtime/src/gs/gpu/gs.wgsl")
    assert not upd._is_engine_ignored_path("assets/lang/en.json")

    # Exact match must return True without network
    with mock.patch.object(upd.urllib.request, "urlopen", side_effect=AssertionError("should not call network")):
        assert upd._prebuilt_matches_target("abc1234", "ABC1234")

    class _FakeResp:
        def __init__(self, payload: dict) -> None:
            self._raw = json.dumps(payload).encode("utf-8")

        def read(self) -> bytes:
            return self._raw

        def __enter__(self):
            return self

        def __exit__(self, *args):
            return False

    # Docs-only commits ahead of manifest -> accepted
    with mock.patch.object(
        upd.urllib.request,
        "urlopen",
        return_value=_FakeResp({"status": "ahead", "files": [{"filename": "README.md"}, {"filename": "docs/PLAYABILITY.md"}]}),
    ):
        assert upd._prebuilt_matches_target("38cdb24", "cda3b4f")

    # Any code/asset/script file changed -> rejected
    with mock.patch.object(
        upd.urllib.request,
        "urlopen",
        return_value=_FakeResp({"status": "ahead", "files": [{"filename": "README.md"}, {"filename": "host/window.cpp"}]}),
    ):
        assert not upd._prebuilt_matches_target("38cdb24", "cda3b4f")

    # Diverged / behind -> rejected
    with mock.patch.object(
        upd.urllib.request,
        "urlopen",
        return_value=_FakeResp({"status": "diverged", "files": [{"filename": "README.md"}]}),
    ):
        assert not upd._prebuilt_matches_target("38cdb24", "cda3b4f")

    # Network failure -> safely rejected
    with mock.patch.object(upd.urllib.request, "urlopen", side_effect=OSError("offline")):
        assert not upd._prebuilt_matches_target("38cdb24", "cda3b4f")

    print("PASS: _prebuilt_matches_target accepts docs-only ahead commits and rejects code/network mismatches")


def test_run_stage_update_schema_and_abi_handoff() -> None:
    import contextlib
    import io
    from unittest import mock

    fake_remote = {
        "channel": "nightly",
        "sha": "02d1db6f3ca929135a765be460abdcdc5348820d",
        "short_sha": "02d1db6",
        "date": "2026-12-02",
        "subject": "Test nightly commit",
    }

    with tempfile.TemporaryDirectory(prefix="nocturne_stage_run_") as td:
        root = Path(td)
        stage_dir = root / "stage"
        install_dir = root / "install"
        install_dir.mkdir(parents=True)

        def _fake_stage_prebuilt(channel: str, target_sha: str, extract_dir: str, emit=None):
            ex = Path(extract_dir)
            (ex / "engine").mkdir(parents=True, exist_ok=True)
            (ex / "Shadow Hearts Nocturne.exe").write_bytes(b"LAUNCHER")
            (ex / "engine" / "nfg_ps2.exe").write_bytes(b"PS2")
            (ex / "engine" / "nfg_psx.exe").write_bytes(b"PSX")
            if emit:
                emit(87, "extract", "Extracting verified binaries...")
            return True, "ok"

        buf = io.StringIO()
        with (
            mock.patch.object(upd.ui, "find_running_exes", return_value=[]),  # no game open on the test machine either
            mock.patch.object(upd.ui, "load_install_config", return_value={"update_channel": "nightly"}),
            mock.patch.object(upd.ui, "resolve_install_dir", return_value=str(install_dir)),
            mock.patch.object(upd, "detect_local_version", return_value={"channel": "nightly", "sha": "df28933", "short_sha": "df28933"}),
            mock.patch.object(upd, "fetch_github_latest", return_value=fake_remote),
            mock.patch.object(upd, "update_repo_source", return_value="zip"),
            mock.patch.object(upd, "_stage_prebuilt_engine", side_effect=_fake_stage_prebuilt),
            mock.patch.object(upd, "detect_installed_games", return_value=["koudelka"]),
            mock.patch.object(upd, "plan_game_dll_updates", return_value=[("koudelka", "recompiler ABI updated")]),
            contextlib.redirect_stdout(buf),
        ):
            rc = upd.run_stage_update("nightly", str(stage_dir))

        out = buf.getvalue()
        assert rc == 0, f"run_stage_update failed (rc={rc}): {out}"
        assert "NOCTURNE_UPD|14|source|" in out and "02d1db6" in out, f"missing expected progress line: {out}"
        assert "NOCTURNE_UPD|95|fallback|" in out, f"expected fallback line on ABI change: {out}"
        meta = json.loads((stage_dir / "stage_meta.json").read_text(encoding="utf-8"))
        assert meta["prebuilt_ok"] is True
        assert meta["needs_console"] is True

        # Verify run_self_update applies staged binaries AND passes --skip-engine to avoid double download
        spawned: list[list[str]] = []
        with (
            mock.patch.object(upd, "_wait_for_pid_exit"),
            mock.patch.object(upd.ui, "load_install_config", return_value={"update_channel": "nightly"}),
            mock.patch.object(upd.ui, "resolve_install_dir", return_value=str(install_dir)),
            mock.patch.object(upd, "detect_local_version", return_value={"channel": "nightly", "sha": "df28933", "short_sha": "df28933"}),
            mock.patch.object(upd, "detect_installed_games", return_value=["koudelka"]),
            mock.patch.object(upd.subprocess, "Popen", side_effect=lambda cmd, **kw: spawned.append(list(cmd))),
        ):
            rc2 = upd.run_self_update("nightly", wait_pid=0, relaunch=True, staged_dir=str(stage_dir))

        assert rc2 == 0
        assert (install_dir / "Shadow Hearts Nocturne.exe").read_bytes() == b"LAUNCHER"
        assert (install_dir / "engine" / "nfg_psx.exe").read_bytes() == b"PSX"
        assert len(spawned) == 1 and "--skip-engine" in spawned[0], f"expected --skip-engine in fallback cmd: {spawned}"
        print("PASS: run_stage_update schema & ABI handoff (--skip-engine) verified")


def test_dev_channels_soft_clean_and_clean_build() -> None:
    # Exact-case canonicalization & dev-channel detection
    assert upd.canonical_channel("nfgodin") == "NfgOdin"
    assert upd.canonical_channel("NfgAnarchy") == "NfgAnarchy"
    assert upd.canonical_channel("NIGHTLY") == "nightly"
    assert upd.canonical_channel("unknown") == "main"
    assert upd.is_dev_channel("NfgOdin") is True
    assert upd.is_dev_channel("NfgAnarchy") is True
    assert upd.is_dev_channel("nightly") is False
    assert upd.is_dev_channel("main") is False

    # Dev branches must never query GitHub Actions prebuilt releases
    assert upd.fetch_prebuilt_engine_release("NfgOdin") is None
    assert upd.fetch_prebuilt_engine_release("NfgAnarchy") is None

    # NFG-RTX special build: its own channel, built locally, never a dev branch, never falls back to main
    assert upd.canonical_channel("nvidia-only") == "NVIDIA-only"
    assert upd._channel_arg("NVIDIA-ONLY") == "NVIDIA-only"
    assert upd.is_special_channel("NVIDIA-only") is True
    assert upd.is_dev_channel("NVIDIA-only") is False
    assert upd.is_local_build_channel("NVIDIA-only") is True
    assert upd.is_local_build_channel("nightly") is False
    assert upd.fetch_prebuilt_engine_release("NVIDIA-only") is None

    # NFG-RTX fetches Streamline (only that SDK) and, on Windows, Microsoft DXC; core channels fetch neither
    calls: list[list[str]] = []
    orig_run = upd.subprocess.run
    orig_sh = upd.ui.resolve_portable_sh
    upd.subprocess.run = lambda cmd, **kw: calls.append(list(cmd))
    upd.ui.resolve_portable_sh = lambda root: "sh"
    want_dxc = os.name == "nt"
    try:
        with tempfile.TemporaryDirectory(prefix="nocturne_rtx_sdk_") as td:
            root = Path(td)
            upd.ensure_special_build_sdks("nightly", repo_root=str(root))
            upd.ensure_special_build_sdks("NfgOdin", repo_root=str(root))
            assert calls == [], f"core channels must not fetch NVIDIA SDKs or DXC: {calls}"
            try:
                upd.ensure_special_build_sdks("NVIDIA-only", repo_root=str(root))
                raise AssertionError("missing fetch script must stop the build")
            except RuntimeError:
                pass
            (root / "scripts").mkdir()
            (root / "scripts" / "fetch_nvidia_sdks.py").write_text("", encoding="utf-8")
            (root / "scripts" / "fetch_dxc.sh").write_text("", encoding="utf-8")
            calls.clear()
            upd.ensure_special_build_sdks("NVIDIA-only", repo_root=str(root))
            assert calls[0][-2:] == ["--only", "streamline"], calls
            assert len(calls) == (2 if want_dxc else 1), calls
            if want_dxc:
                assert calls[1][0] == "sh" and calls[1][1].endswith("fetch_dxc.sh"), calls
            hdr = root / "third_party" / "nvidia" / "streamline" / "include"
            hdr.mkdir(parents=True)
            (hdr / "sl.h").write_text("", encoding="utf-8")
            dxc = root / "third_party" / "dxc"
            dxc.mkdir(parents=True)
            (dxc / "dxcompiler.dll").write_text("", encoding="utf-8")
            calls.clear()
            upd.ensure_special_build_sdks("NVIDIA-only", repo_root=str(root))
            assert calls == [], f"Streamline and DXC already present must not download again: {calls}"
    finally:
        upd.subprocess.run = orig_run
        upd.ui.resolve_portable_sh = orig_sh

    # Soft-clean manifest removes stale source files while protecting user data
    with tempfile.TemporaryDirectory(prefix="nocturne_softclean_") as td:
        root = Path(td)
        (root / "host").mkdir(parents=True)
        (root / "games" / "koudelka").mkdir(parents=True)
        stale_src = root / "host" / "old_dev_only.cpp"
        kept_src = root / "host" / "shared.cpp"
        save_file = root / "games" / "koudelka" / "memcard.mcr"
        ini_file = root / "launcher.ini"
        stale_src.write_text("// old\n", encoding="utf-8")
        kept_src.write_text("// keep\n", encoding="utf-8")
        save_file.write_bytes(b"MC_DATA")
        ini_file.write_text("update_channel=NfgOdin\n", encoding="utf-8")

        # Initial manifest from previous branch
        upd._soft_clean_stale_synced_files(str(root), {"host/old_dev_only.cpp", "host/shared.cpp", "games/koudelka/memcard.mcr", "launcher.ini"})
        # Switch to new branch without old_dev_only.cpp
        removed = upd._soft_clean_stale_synced_files(str(root), {"host/shared.cpp"})
        assert removed == 1, f"expected 1 stale source file removed, got {removed}"
        assert not stale_src.exists(), "stale dev source file should be removed by soft clean"
        assert kept_src.exists(), "shared source file should remain"
        assert save_file.exists(), "protected user save file must never be removed"
        assert ini_file.exists(), "protected launcher.ini must never be removed"

    # Dev channel run_stage_update forces local build console + propagates --clean-build
    import io
    from contextlib import redirect_stdout
    from unittest import mock

    with tempfile.TemporaryDirectory(prefix="nocturne_devstage_") as td:
        root = Path(td)
        stage_dir = root / "stage"
        install_dir = root / "install"
        install_dir.mkdir(parents=True)
        buf = io.StringIO()
        with (
            mock.patch.object(upd.ui, "find_running_exes", return_value=[]),  # no game open on the test machine either
            mock.patch.object(upd.ui, "load_install_config", return_value={"update_channel": "NfgOdin"}),
            mock.patch.object(upd.ui, "resolve_install_dir", return_value=str(install_dir)),
            mock.patch.object(upd, "detect_local_version", return_value={"channel": "NfgOdin", "sha": "1111111", "short_sha": "1111111"}),
            mock.patch.object(upd, "fetch_github_latest", return_value={"channel": "NfgOdin", "sha": "2222222deadbeef", "short_sha": "2222222", "date": "2026-12-03", "subject": "WIP dev"}),
            mock.patch.object(upd, "update_repo_source", return_value="zip"),
            mock.patch.object(upd, "detect_installed_games", return_value=[]),
            redirect_stdout(buf),
        ):
            rc = upd.run_stage_update("NfgOdin", stage_dir=str(stage_dir), clean_build=True)
        assert rc == 0, f"dev run_stage_update failed: {buf.getvalue()}"
        meta = json.loads((stage_dir / "stage_meta.json").read_text(encoding="utf-8"))
        assert meta["channel"] == "NfgOdin"
        assert meta["prebuilt_ok"] is False
        assert meta["needs_console"] is True
        assert meta["clean_build"] is True

        spawned: list[list[str]] = []
        with (
            mock.patch.object(upd, "_wait_for_pid_exit"),
            mock.patch.object(upd.ui, "load_install_config", return_value={"update_channel": "NfgOdin"}),
            mock.patch.object(upd.ui, "resolve_install_dir", return_value=str(install_dir)),
            mock.patch.object(upd, "detect_local_version", return_value={"channel": "NfgOdin", "sha": "1111111", "short_sha": "1111111"}),
            mock.patch.object(upd.subprocess, "Popen", side_effect=lambda cmd, **kw: spawned.append(list(cmd))),
        ):
            rc2 = upd.run_self_update("NfgOdin", wait_pid=0, relaunch=True, staged_dir=str(stage_dir))
        assert rc2 == 0
        assert len(spawned) == 1
        assert "--channel" in spawned[0] and "NfgOdin" in spawned[0]
        assert "--clean-build" in spawned[0], f"expected --clean-build in spawned cmd: {spawned[0]}"
        print("PASS: dev channels, soft-clean protection, and --clean-build propagation verified")


def test_game_dll_sync_rebuilds_stale_modules() -> None:
    from contextlib import redirect_stdout
    import io
    from unittest import mock

    ui = upd.ui
    eng = {"psx": {"engine": "psx", "abi": 4, "layout": "0xNEW"}, "ps2": {"engine": "ps2", "abi": 9, "layout": "0xPS2"}}

    with tempfile.TemporaryDirectory() as td:
        root = Path(td)
        for slug in ("koudelka", "sh1"):
            (root / "games" / slug).mkdir(parents=True)
            (root / "games" / slug / "game.dll").write_bytes(b"OLD-" + slug.encode())

        # Fake DLL probes keyed by file contents: OLD koudelka is stale (old layout), sh1 already matches.
        def fake_probe(path: str, kind: str):
            data = Path(path).read_bytes()
            if data.startswith(b"NEW"):
                return {"abi": 4, "layout": "0xNEW"}
            if data == b"BADBUILD":
                return {"abi": 4, "layout": "0xSTILLOLD"}
            if kind == "ps2":
                return {"abi": 9, "layout": "0xPS2"}
            return {"abi": 4, "layout": "0xOLD"}

        # Planner: only koudelka is stale; sh2/sh3 (not installed) and missing engines are ignored.
        plan = ui.plan_game_dll_sync(str(root), eng, probe_dll=fake_probe)
        assert plan == [("koudelka", "psx", "psx_game_dll")], plan
        assert ui.plan_game_dll_sync(str(root), {"psx": None, "ps2": None}, probe_dll=fake_probe) == []
        assert not ui.abi_matches({"abi": 4, "layout": "0xA"}, {"abi": 4, "layout": "0xB"})
        assert ui.abi_matches({"abi": 4, "layout": "0xA"}, {"abi": 4, "layout": "0xA", "engine": "psx"})

        # Fake checkout with an existing build/native-koudelka; the fake ninja build writes its game.dll.
        repo_root = root / "repo"
        native = repo_root / "build" / "native-koudelka"
        native.mkdir(parents=True)
        (native / "build.ninja").write_text("# fake build file")
        builds = {"count": 0}

        def write_cache(home: str) -> None:
            (native / "CMakeCache.txt").write_text(f"# fake cache\nCMAKE_HOME_DIRECTORY:INTERNAL={home}\n")

        # CMake records the checkout with forward slashes; on Windows the case can differ too.
        own_home = str(repo_root).replace("\\", "/")
        write_cache(own_home.upper() if os.name == "nt" else own_home)

        def run_sync(build_output: bytes) -> list[str]:
            def fake_build(cmd, label, env=None):
                assert "psx_game_dll" in cmd and str(native) in cmd, cmd
                builds["count"] += 1
                (native / "game.dll").write_bytes(build_output)

            with (
                mock.patch.object(ui, "probe_engine_abi", side_effect=lambda exe, install_dir=None: eng["psx" if "psx" in exe else "ps2"]),
                mock.patch.object(ui, "probe_game_dll_abi", side_effect=fake_probe),
                mock.patch.object(ui, "run_ninja_with_progress", side_effect=fake_build),
                redirect_stdout(io.StringIO()),
            ):
                return ui.sync_game_dlls_with_engine(str(root), jobs=2, kinds=["psx", "ps2"], repo_root=str(repo_root))

        # 0) No build directory for a stale module -> reported, nothing touched.
        (native / "build.ninja").rename(native / "build.ninja.off")
        assert run_sync(b"NEW-koudelka") == ["koudelka"]
        assert (root / "games" / "koudelka" / "game.dll").read_bytes() == b"OLD-koudelka"
        (native / "build.ninja.off").rename(native / "build.ninja")

        # 0b) Build folder configured for a different (copied/moved) checkout -> skipped without building.
        other = root / "other_checkout"
        other.mkdir()
        write_cache(str(other).replace("\\", "/"))
        assert run_sync(b"NEW-koudelka") == ["koudelka"]
        assert builds["count"] == 0, "must not build a folder that belongs to another checkout"
        assert (root / "games" / "koudelka" / "game.dll").read_bytes() == b"OLD-koudelka"
        # 0c) Build folder with no CMakeCache.txt -> origin unknown, also skipped.
        (native / "CMakeCache.txt").unlink()
        assert run_sync(b"NEW-koudelka") == ["koudelka"] and builds["count"] == 0
        write_cache(own_home.upper() if os.name == "nt" else own_home)

        # 1) Rebuild produces a module that still mismatches -> old module is kept, slug reported as stale.
        left = run_sync(b"BADBUILD")
        assert left == ["koudelka"], left
        assert (root / "games" / "koudelka" / "game.dll").read_bytes() == b"OLD-koudelka"

        # 2) Rebuild produces a matching module -> backed up and restaged; sh1 untouched.
        left = run_sync(b"NEW-koudelka")
        assert left == [], left
        assert (root / "games" / "koudelka" / "game.dll").read_bytes() == b"NEW-koudelka"
        backups = list((root / "games" / "koudelka" / "backups").glob("game_dll_*.dll"))
        assert len(backups) == 1 and backups[0].read_bytes() == b"OLD-koudelka", backups
        assert (root / "games" / "sh1" / "game.dll").read_bytes() == b"OLD-sh1"
        assert not (root / "games" / "sh1" / "backups").exists()
    print("PASS: game.dll sync rebuilds & restages only stale modules, keeps old module on bad rebuild, backs up first")


def test_game_dll_sync_match_message_only_for_checked_modules() -> None:
    from contextlib import redirect_stdout
    import io
    from unittest import mock

    ui = upd.ui
    abi = {"psx": {"abi": 4, "layout": "0xA"}, "ps2": {"abi": 2, "layout": "0xB"}}
    with tempfile.TemporaryDirectory() as td:
        root = Path(td)

        def sync_output() -> str:
            out = io.StringIO()
            with (
                mock.patch.object(ui, "probe_engine_abi", side_effect=lambda exe, install_dir=None: abi["psx" if "psx" in exe else "ps2"]),
                mock.patch.object(ui, "probe_game_dll_abi", side_effect=lambda p, kind: abi[kind]),
                redirect_stdout(out),
            ):
                assert ui.sync_game_dlls_with_engine(str(root), 2) == []
            return out.getvalue()

        assert "match" not in sync_output(), "no modules installed, so nothing was checked"
        (root / "games" / "sh1").mkdir(parents=True)
        (root / "games" / "sh1" / "game.dll").write_bytes(b"x")
        text = sync_output()
        assert "match" in text and "(sh1)" in text, text
    print("PASS: game.dll sync only reports a match for modules it actually checked")


def test_builders_reset_build_dirs_from_other_checkouts() -> None:
    from contextlib import redirect_stdout
    import io
    from unittest import mock

    ui = upd.ui
    import sh1_build as sh1

    def make_build_dir(path: Path, home: str, with_exe: bool = False) -> None:
        path.mkdir(parents=True)
        (path / "CMakeCache.txt").write_text(f"CMAKE_HOME_DIRECTORY:INTERNAL={home}\n")
        (path / "build.ninja").write_text("# fake\n")
        (path / "CMakeFiles").mkdir()
        (path / "CMakeFiles" / "keep.obj").write_bytes(b"obj")
        if with_exe:
            (path / ("chdunpack.exe" if os.name == "nt" else "chdunpack")).write_bytes(b"exe")

    with tempfile.TemporaryDirectory() as td:
        root = Path(td)
        repo = root / "repo"
        repo.mkdir()
        other = str(root / "old_checkout").replace("\\", "/")
        own = str(repo).replace("\\", "/")

        # Helper: own folder untouched, missing cache untouched, foreign folder loses only cache + build.ninja.
        make_build_dir(root / "own", own)
        make_build_dir(root / "foreign", other)
        (root / "nocache").mkdir()
        with redirect_stdout(io.StringIO()):
            assert not ui.reset_foreign_build_dir(str(root / "own"), str(repo))
            assert not ui.reset_foreign_build_dir(str(root / "nocache"), str(repo))
            assert ui.reset_foreign_build_dir(str(root / "foreign"), str(repo))
        assert (root / "own" / "build.ninja").exists() and (root / "own" / "CMakeCache.txt").exists()
        assert not (root / "foreign" / "build.ninja").exists() and not (root / "foreign" / "CMakeCache.txt").exists()
        assert (root / "foreign" / "CMakeFiles" / "keep.obj").exists(), "object files must be kept"
        assert ui.build_dir_was_reset(str(root / "foreign")) and not ui.build_dir_was_reset(str(root / "own"))

        # Real SH1 builder functions, pointed at temp folders.
        def run_builder(native: Path, tools: Path, runtime_glob_dir: Path):
            spinner, ninja = mock.Mock(), mock.Mock()
            with (
                mock.patch.object(sh1, "ROOT", str(repo)),
                mock.patch.object(sh1, "NATIVE_BUILD", str(native)),
                mock.patch.object(sh1, "TOOLS_BUILD", str(tools)),
                mock.patch.object(sh1, "BUILD_DIR", str(runtime_glob_dir)),
                mock.patch.object(sh1.ui, "run_spinner_cmd", spinner),
                mock.patch.object(sh1, "run_ninja_with_progress", ninja),
                redirect_stdout(io.StringIO()),
            ):
                sh1.ensure_native_cmake(None)
                sh1.ensure_chdunpack()
                rt = sh1.find_runtime_build_dir()
            return spinner, ninja, rt

        # Normal checkout: nothing reconfigured, existing chdunpack reused, own runtime build found (no regression).
        normal = root / "normal"
        make_build_dir(normal / "native-sh1", own)
        make_build_dir(normal / "tools", own, with_exe=True)
        make_build_dir(normal / "runtime-native-a", own)
        spinner, ninja, rt = run_builder(normal / "native-sh1", normal / "tools", normal)
        assert spinner.call_count == 0, spinner.call_args_list
        assert ninja.call_count == 0, ninja.call_args_list
        assert rt and rt.endswith("runtime-native-a"), rt

        # Copied/moved checkout: native and tools get reconfigured from this repo, chdunpack rebuilt, foreign runtime ignored.
        moved = root / "moved"
        make_build_dir(moved / "native-sh1", other)
        make_build_dir(moved / "tools", other, with_exe=True)
        make_build_dir(moved / "runtime-native-a", other)
        spinner, ninja, rt = run_builder(moved / "native-sh1", moved / "tools", moved)
        configured = [c.args[0] for c in spinner.call_args_list]
        assert any("-B" in c and c[c.index("-B") + 1] == str(moved / "native-sh1") and c[c.index("-S") + 1] == str(repo) for c in configured), configured
        assert any("-B" in c and c[c.index("-B") + 1] == str(moved / "tools") for c in configured), configured
        assert any("chdunpack" in c.args[0] for c in ninja.call_args_list), "stale chdunpack.exe from the other checkout must be rebuilt"
        assert rt is None, rt
    print("PASS: builders reset build folders from other checkouts, leave normal ones alone")


def test_zip_install_knows_its_commit() -> None:
    """A release zip has no .git and no installed_commit; the launcher's build stamp must stop a false update."""
    from unittest import mock

    remote = {"channel": "nightly", "sha": "19ec45d28df2eca85f80bb2c90c92df59dac2ee6", "short_sha": "19ec45d",
              "date": "2026-12-05", "subject": "x"}
    with mock.patch.object(upd, "_git_cmd", return_value=""):
        # Before the fix: nothing known, so every check said "update available" and "channel switch".
        bare = upd.detect_local_version({})
        assert bare["sha"] == "" and bare["channel"] == "main"
        cmp = upd.compare_versions(bare, remote)
        assert cmp["update_available"] and cmp["channel_switch"]

        # The launcher passes its 7-character stamp and the channel it checks: same commit means up to date.
        local = upd.detect_local_version({}, build_commit="19ec45d", channel_hint="nightly")
        assert local["sha"] == "19ec45d" and local["channel"] == "nightly"
        cmp = upd.compare_versions(local, remote)
        assert cmp["up_to_date"] and not cmp["update_available"] and not cmp["channel_switch"]

        # A newer remote commit is still an update.
        newer = dict(remote, sha="aaaaaaa" + "0" * 33, short_sha="aaaaaaa")
        assert upd.compare_versions(local, newer)["update_available"]

        # A stamp that is not a commit id is ignored.
        assert upd.detect_local_version({}, build_commit="unknown", channel_hint="nightly")["sha"] == ""
        assert upd.detect_local_version({}, build_commit="19ec4", channel_hint="nightly")["sha"] == ""

        # A commit recorded by an update wins over the stamp (a prebuilt engine can lag on docs-only commits).
        cfg = {"update_channel": "nightly", "installed_commit": remote["sha"]}
        rec = upd.detect_local_version(cfg, build_commit="1111111", channel_hint="main")
        assert rec["sha"] == remote["sha"] and rec["channel"] == "nightly"

    # A git checkout still reports its own HEAD, whatever the launcher says.
    def fake_git(args: list[str]) -> str:
        if args == ["rev-parse", "HEAD"]:
            return "beef" * 10
        if args == ["rev-parse", "--abbrev-ref", "HEAD"]:
            return "nightly"
        return ""
    with mock.patch.object(upd, "_git_cmd", side_effect=fake_git):
        g = upd.detect_local_version({}, build_commit="19ec45d", channel_hint="main")
        assert g["sha"] == "beef" * 10 and g["channel"] == "nightly"

    # Short ids shorter than 7 never count as a match.
    assert not upd.compare_versions({"channel": "nightly", "sha": "19ec"}, remote)["up_to_date"]
    print("PASS: zip installs use the launcher build stamp, no false update, recorded commit and git still win")


def test_fetch_changes_lists_whats_new() -> None:
    from unittest import mock

    class _FakeResp:
        def __init__(self, payload: dict) -> None:
            self._raw = json.dumps(payload).encode("utf-8")

        def read(self) -> bytes:
            return self._raw

        def __enter__(self):
            return self

        def __exit__(self, *args):
            return False

    def commit(sha: str, msg: str, parents: int = 1) -> dict:
        return {"sha": sha * 40 if len(sha) == 1 else sha, "commit": {"message": msg}, "parents": [{}] * parents}

    payload = {
        "status": "ahead",
        "total_commits": 4,
        "commits": [
            commit("a", "Oldest fix\n\nbody text"),
            commit("b", "Merge branch 'x' into nightly", parents=2),
            commit("c", "Middle change"),
            commit("d", "Newest feature"+"\n\nDev details."+"\n\nPlayer-Notes: You can now do the thing."+"\nCo-Authored-By: X <x@y>"),
        ],
    }
    with mock.patch.object(upd.urllib.request, "urlopen", return_value=_FakeResp(payload)) as op:
        lines, notes, total = upd.fetch_changes("19ec45d", "b519dc2")
        assert "/compare/19ec45d...b519dc2" in op.call_args[0][0].full_url
    assert lines == ["Newest feature (ddddddd)", "Middle change (ccccccc)", "Oldest fix (aaaaaaa)"], lines
    assert total == 3, total
    assert notes == ["You can now do the thing.", "", ""], notes

    # More than the cap: only the newest _MAX_CHANGES come back, the total still counts all (and the ones past 250).
    many = {"status": "ahead", "total_commits": 300, "commits": [commit(f"{i:07x}", f"change {i}") for i in range(250)]}
    with mock.patch.object(upd.urllib.request, "urlopen", return_value=_FakeResp(many)):
        lines, notes, total = upd.fetch_changes("19ec45d", "b519dc2")
    assert len(notes) == len(lines) == upd._MAX_CHANGES and lines[0].startswith("change 249 ") and total == 300, (len(lines), lines[0], total)

    # Diverged (channel switch) still lists what the other branch brings.
    with mock.patch.object(upd.urllib.request, "urlopen", return_value=_FakeResp({**payload, "status": "diverged"})):
        assert upd.fetch_changes("19ec45d", "b519dc2")[2] == 3

    # Behind / identical, offline, junk, unknown or equal local ids: no list, and no network for bad ids.
    with mock.patch.object(upd.urllib.request, "urlopen", return_value=_FakeResp({**payload, "status": "behind"})):
        assert upd.fetch_changes("19ec45d", "b519dc2") == ([], [], 0)
    with mock.patch.object(upd.urllib.request, "urlopen", side_effect=OSError("offline")):
        assert upd.fetch_changes("19ec45d", "b519dc2") == ([], [], 0)
    with mock.patch.object(upd.urllib.request, "urlopen", return_value=_FakeResp({"status": "ahead", "commits": "junk"})):
        assert upd.fetch_changes("19ec45d", "b519dc2") == ([], [], 0)
    with mock.patch.object(upd.urllib.request, "urlopen", side_effect=AssertionError("should not call network")):
        assert upd.fetch_changes("unknown", "b519dc2") == ([], [], 0)
        assert upd.fetch_changes("", "b519dc2") == ([], [], 0)
        assert upd.fetch_changes("b519dc2", "b519dc2aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa") == ([], [], 0)

    # player_note: the Player-Notes line, folded continuation lines, any case, cut at a word, none gives "".
    assert upd.player_note("Title\n\nbody\n\nplayer-notes:  Short one.") == "Short one."
    assert upd.player_note("T\n\nPlayer-Notes: First part\n  and the rest.\nCo-Authored-By: X") == "First part and the rest."
    assert upd.player_note("Title only") == ""
    assert upd.player_note("T\nPlayer-Notes:") == ""
    long_note = upd.player_note("T\nPlayer-Notes: " + "word " * 100)
    assert len(long_note) <= upd._MAX_NOTE_CHARS and long_note.endswith("...") and not long_note.endswith(" ..."), long_note
    print("PASS: fetch_changes lists the commits an update brings, newest first, with player notes, and fails quietly")


def test_stage_update_refuses_while_a_game_runs() -> None:
    """A Quick Update started with a game open must stop in the Launcher, before anything is fetched or swapped.

    The swap step can only wait for the Launcher to exit. With a game open it replaced the Launcher, failed on the
    locked engine EXE, and the console fallback then refused (apps open) without relaunching anything.
    """
    import contextlib
    import io
    from unittest import mock

    with tempfile.TemporaryDirectory(prefix="nocturne_stage_busy_") as td:
        stage_dir = Path(td) / "stage"
        buf = io.StringIO()
        with (
            mock.patch.object(upd.ui, "load_install_config", return_value={"update_channel": "nightly"}),
            mock.patch.object(upd.ui, "resolve_install_dir", return_value=td),
            mock.patch.object(upd, "detect_local_version", return_value={"channel": "nightly", "sha": "df28933", "short_sha": "df28933"}),
            mock.patch.object(upd.ui, "find_running_exes", return_value=["nfg_ps2.exe"]),
            mock.patch.object(upd, "fetch_github_latest", side_effect=AssertionError("must not check GitHub")),
            mock.patch.object(upd, "update_repo_source", side_effect=AssertionError("must not sync source")),
            mock.patch.object(upd, "_stage_prebuilt_engine", side_effect=AssertionError("must not download")),
            contextlib.redirect_stdout(buf),
        ):
            rc = upd.run_stage_update("nightly", str(stage_dir))
        out = buf.getvalue()
        assert rc != 0, f"stage must fail while a game runs: {out}"
        assert "NOCTURNE_UPD|-1|game_running|" in out, f"expected a game_running error line: {out}"
        assert not (stage_dir / "stage_meta.json").exists(), "nothing may be staged while a game runs"

        # The Launcher's own EXE being open is expected (it started the update) and must not block it.
        with (
            mock.patch.object(upd.ui, "load_install_config", return_value={"update_channel": "nightly"}),
            mock.patch.object(upd.ui, "resolve_install_dir", return_value=td),
            mock.patch.object(upd, "detect_local_version", return_value={"channel": "nightly", "sha": "df28933", "short_sha": "df28933"}),
            mock.patch.object(upd.ui, "find_running_exes", side_effect=lambda names: [n for n in ["Shadow Hearts Nocturne.exe"] if n in names]),
            mock.patch.object(upd, "fetch_github_latest", side_effect=RuntimeError("offline")),
            contextlib.redirect_stdout(io.StringIO()) as out2,
        ):
            upd.run_stage_update("nightly", str(stage_dir))
        assert "game_running" not in out2.getvalue(), out2.getvalue()
    print("PASS: Quick Update stops in the Launcher while a game is open, before downloading or swapping")


def test_staged_apply_is_all_or_nothing() -> None:
    """A swap that cannot replace one binary puts back every binary it already replaced and leaves no temp files."""
    from unittest import mock

    if os.name != "nt":
        print("SKIP: all-or-nothing swap test needs Windows file locking")
        return
    with tempfile.TemporaryDirectory(prefix="nocturne_swap_lock_") as td:
        root = Path(td)
        extract = root / "extract"
        install = root / "install"
        (extract / "engine").mkdir(parents=True)
        (install / "engine").mkdir(parents=True)
        for rel, tag in (("Shadow Hearts Nocturne.exe", "LAUNCHER"), ("engine/nfg_ps2.exe", "PS2"), ("engine/nfg_psx.exe", "PSX")):
            (extract / rel).write_bytes(b"NEW_" + tag.encode())
            (install / rel).write_bytes(b"OLD_" + tag.encode())
        # An open handle without delete sharing stands in for a running engine EXE.
        with open(install / "engine" / "nfg_psx.exe", "rb"), mock.patch.object(upd.time, "sleep"):
            ok = upd._apply_staged_extract(str(extract), str(install))
        assert ok is False, "a swap that hit a locked binary must report failure"
        assert (install / "Shadow Hearts Nocturne.exe").read_bytes() == b"OLD_LAUNCHER", "launcher was not rolled back"
        assert (install / "engine" / "nfg_ps2.exe").read_bytes() == b"OLD_PS2", "PS2 engine was not rolled back"
        assert (install / "engine" / "nfg_psx.exe").read_bytes() == b"OLD_PSX"
        leftovers = [p.name for p in install.rglob("*") if p.name.endswith((".upd_tmp", ".upd_bak"))]
        assert not leftovers, f"swap left temp files behind: {leftovers}"

        # With nothing locked the same swap goes through and cleans up after itself.
        assert upd._apply_staged_extract(str(extract), str(install)) is True
        assert (install / "engine" / "nfg_psx.exe").read_bytes() == b"NEW_PSX"
        assert (install / "Shadow Hearts Nocturne.exe").read_bytes() == b"NEW_LAUNCHER"
        leftovers = [p.name for p in install.rglob("*") if p.name.endswith((".upd_tmp", ".upd_bak"))]
        assert not leftovers, f"swap left temp files behind: {leftovers}"
    print("PASS: staged swap is all-or-nothing and rolls back on a locked binary")


def test_failed_staged_apply_relaunches_launcher() -> None:
    """When the staged swap fails, the player gets the Launcher back instead of a console that exits on its own."""
    from unittest import mock

    with tempfile.TemporaryDirectory(prefix="nocturne_swap_fail_") as td:
        stage_dir = Path(td) / "stage"
        (stage_dir / "extract").mkdir(parents=True)
        (stage_dir / "stage_meta.json").write_text(json.dumps({
            "channel": "nightly", "remote": {}, "prebuilt_ok": True, "needs_console": False,
            "clean_build": False, "extract_dir": str(stage_dir / "extract"),
        }), encoding="utf-8")
        spawned: list[list[str]] = []
        relaunched: list[str] = []
        with (
            mock.patch.object(upd, "_wait_for_pid_exit"),
            mock.patch.object(upd.ui, "load_install_config", return_value={"update_channel": "nightly"}),
            mock.patch.object(upd.ui, "resolve_install_dir", return_value=td),
            mock.patch.object(upd, "detect_local_version", return_value={"channel": "nightly", "sha": "df28933", "short_sha": "df28933"}),
            mock.patch.object(upd, "_apply_staged_extract", return_value=False),
            mock.patch.object(upd, "_relaunch_launcher", side_effect=lambda d, exe=None: relaunched.append(d) or True),
            mock.patch.object(upd.subprocess, "Popen", side_effect=lambda cmd, **kw: spawned.append(list(cmd))),
        ):
            rc = upd.run_self_update("nightly", wait_pid=0, relaunch=True, staged_dir=str(stage_dir))
        assert relaunched, "the Launcher must come back after a failed swap"
        assert not spawned, f"no console fallback after a failed swap: {spawned}"
        assert rc != 0
        assert not stage_dir.exists(), "the stage folder is removed after a failed swap"
    print("PASS: a failed staged swap relaunches the Launcher")


def test_auto_update_stage_and_apply() -> None:
    """Auto Update: download in the background without touching the install, reuse a finished download, leave
    builds to Quick Update, and install on close only when nothing runs and the branch has not moved on."""
    import contextlib
    import io
    from unittest import mock

    remote = {"channel": "nightly", "sha": "a" * 40, "short_sha": "aaaaaaa", "date": "2026-12-17", "subject": "Fix things"}
    newer = dict(remote, sha="b" * 40, short_sha="bbbbbbb")

    with tempfile.TemporaryDirectory(prefix="nocturne_auto_") as td:
        root = Path(td)
        install_dir = root / "install"
        install_dir.mkdir()
        stage_root = install_dir / "updates" / "auto"
        result_path = install_dir / "updates" / "auto_update_result.json"
        downloads: list[str] = []

        def _fake_stage_prebuilt(channel, target_sha, extract_dir, emit=None):
            downloads.append(target_sha)
            ex = Path(extract_dir)
            (ex / "engine").mkdir(parents=True, exist_ok=True)
            for rel in ("Shadow Hearts Nocturne.exe", "engine/nfg_ps2.exe", "engine/nfg_psx.exe"):
                (ex / rel).write_bytes(b"NEW")
            return True, "ok"

        def stage(channel, latest, plan=()):
            buf = io.StringIO()
            with (
                contextlib.redirect_stdout(buf),
                mock.patch.object(upd.ui, "load_install_config", return_value={"update_channel": channel}),
                mock.patch.object(upd.ui, "resolve_install_dir", return_value=str(install_dir)),
                mock.patch.object(upd, "detect_local_version", return_value={"channel": channel, "sha": "1234567", "short_sha": "1234567"}),
                mock.patch.object(upd, "fetch_github_latest", return_value=latest),
                mock.patch.object(upd, "update_repo_source", side_effect=AssertionError("stage must not sync source")),
                mock.patch.object(upd, "_stage_prebuilt_engine", side_effect=_fake_stage_prebuilt),
                mock.patch.object(upd, "detect_installed_games", return_value=["koudelka"]),
                mock.patch.object(upd, "plan_game_dll_updates", return_value=list(plan)),
            ):
                rc = upd.run_auto_stage(channel, str(stage_root))
            lines = [ln for ln in buf.getvalue().splitlines() if ln.startswith("NOCTURNE_UPD|")]
            return rc, (lines[-1].split("|")[2] if lines else "")

        # A plain download ends ready, and nothing outside updates/ changed.
        rc, last = stage("nightly", remote)
        assert rc == 0 and last == "ready", (rc, last)
        assert (stage_root / "ready" / "extract" / "engine" / "nfg_ps2.exe").is_file()
        assert sorted(p.name for p in install_dir.iterdir()) == ["updates"]
        # A second start for the same commit reuses it.
        rc, last = stage("nightly", remote)
        assert rc == 0 and last == "ready" and downloads == ["a" * 40], downloads

        applied: list[str] = []
        synced: list[str] = []

        def apply(running=(), latest=remote, swap_ok=True):
            with (
                mock.patch.object(upd, "_wait_for_pid_exit"),
                mock.patch.object(upd.ui, "find_running_exes", return_value=list(running)),
                mock.patch.object(upd.ui, "load_install_config", return_value={"update_channel": "nightly"}),
                mock.patch.object(upd.ui, "save_install_config"),
                mock.patch.object(upd.ui, "resolve_install_dir", return_value=str(install_dir)),
                mock.patch.object(upd, "fetch_github_latest", return_value=latest),
                mock.patch.object(upd, "update_repo_source", side_effect=lambda ch: synced.append(ch) or "zip"),
                mock.patch.object(upd, "_apply_staged_extract", side_effect=lambda ex, inst: applied.append(ex) or swap_ok),
                mock.patch.object(upd, "detect_installed_games", return_value=[]),
                mock.patch.object(upd.subprocess, "Popen", side_effect=AssertionError("Auto Update never opens a console")),
            ):
                return upd.run_auto_apply(str(stage_root), wait_pid=0)

        # A game is open: nothing happens and the download stays.
        assert apply(running=["nfg_psx.exe"]) == 0
        assert not applied and not synced and (stage_root / "ready").is_dir() and not result_path.exists()
        # The swap fails: the download stays and the next start is told.
        assert apply(swap_ok=False) == 1
        assert (stage_root / "ready").is_dir()
        assert json.loads(result_path.read_text(encoding="utf-8"))["ok"] is False
        result_path.unlink()
        # Clean close: source synced, files swapped, result written, download removed.
        applied.clear(); synced.clear()
        assert apply() == 0
        assert synced == ["nightly"] and len(applied) == 1
        res = json.loads(result_path.read_text(encoding="utf-8"))
        assert res["ok"] is True and res["short_sha"] == "aaaaaaa" and res["subject"] == "Fix things", res
        assert not (stage_root / "ready").exists()

        # The branch moved on before the close: the old download is dropped, nothing installed.
        stage("nightly", remote)
        applied.clear(); synced.clear(); result_path.unlink()
        assert apply(latest=newer) == 0
        assert not applied and not synced and not (stage_root / "ready").exists() and not result_path.exists()

        # A game module rebuild is needed: the download is kept for Quick Update and never installed on close.
        rc, last = stage("nightly", newer, plan=[("koudelka", "ABI changed")])
        assert rc == 0 and last == "fallback", last
        assert apply(latest=newer) == 0 and not applied

        # Dev branches build locally: nothing is downloaded and the launcher is told to use Quick Update.
        downloads.clear()
        rc, last = stage("NfgOdin", dict(remote, channel="NfgOdin", sha="c" * 40, short_sha="ccccccc"))
        assert rc == 0 and last == "fallback" and not downloads, (last, downloads)
    print("PASS: Auto Update downloads quietly and installs only on a clean close")


if __name__ == "__main__":
    test_parse_semver()
    test_sync_bundled_mods_uses_slugs()
    test_sync_bundled_mods_prunes_staged_only()
    test_staged_update_apply_and_cleanup()
    test_prebuilt_matches_target_docs_only()
    test_run_stage_update_schema_and_abi_handoff()
    test_stage_update_refuses_while_a_game_runs()
    test_staged_apply_is_all_or_nothing()
    test_failed_staged_apply_relaunches_launcher()
    test_dev_channels_soft_clean_and_clean_build()
    test_game_dll_sync_rebuilds_stale_modules()
    test_game_dll_sync_match_message_only_for_checked_modules()
    test_builders_reset_build_dirs_from_other_checkouts()
    test_zip_install_knows_its_commit()
    test_fetch_changes_lists_whats_new()
    test_auto_update_stage_and_apply()
    print("ALL NOCTURNE UPDATER TESTS PASSED!")

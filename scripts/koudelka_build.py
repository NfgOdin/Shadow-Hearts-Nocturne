#!/usr/bin/env python3
# Written by NFG.
"""Shadow Hearts: Nocturne — Koudelka (1999, PS1 NTSC-U, 4 Discs) End-to-End Builder.

1. Prepares the ISO-free deduplicated 4-disc virtual folder under
   <install_dir>/games/koudelka/disc_files/ (preserving bit-exact Mode 2 Form 2 XA/STR streams)
   and extracts the PS-X EXE (SLUS_010.51) + 6 code overlays.
2. Builds nfg_psxrecomp and statically translates SLUS_010.51 + all 6 overlays
   (4,669 functions / 255,300 MIPS R3000A + GTE instructions) into 16 C++20 units.
3. Compiles psxrun + nfg_psxruntime + nocturne_launcher with a live progress bar
   and stages <install_dir>/games/koudelka/game.dll + engine/nfg_psx.exe + Shadow Hearts Nocturne.exe.
"""
from __future__ import annotations

import argparse
from collections import Counter
import os
import shutil
import struct
import sys
import time

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.dirname(SCRIPT_DIR)
GEN_DIR = os.path.join(REPO_ROOT, "generated", "koudelka")
BUILD_DIR = os.path.join(REPO_ROOT, "build", "native-koudelka")

sys.path.insert(0, SCRIPT_DIR)
import koudelka_prepare  # noqa: E402
import nocturne_ui as ui  # noqa: E402

# Default NTSC-U (SLUS_010.51) overlay load bases (used as safe fallback if auto-detection is inconclusive).
OVERLAY_SPECS = [
    ("BATTLE.BIN", "0x800B6DF0"),
    ("CAPTURE.BIN", "0x800B6DF0"),
    ("EFFECT.BIN", "0x800D5DAC"),
    ("FIELD.BIN", "0x800B6DF0"),
    ("GAMEEND.BIN", "0x800B6DF0"),
    ("MOVIE.BIN", "0x800B6DF0"),
]

PRIMARY_SLOT_OVERLAYS = {"BATTLE.BIN", "CAPTURE.BIN", "FIELD.BIN", "GAMEEND.BIN", "MOVIE.BIN"}
PSX_RAM_START = 0x80010000
PSX_RAM_LIMIT = 0x801F8000


def read_psx_exe_end(exe_path: str) -> int:
    """Return the end virtual address (t_addr + t_size) from a PS-X EXE header, or 0 if invalid."""
    if not exe_path or not os.path.isfile(exe_path):
        return 0
    try:
        with open(exe_path, "rb") as f:
            hdr = f.read(0x40)
    except OSError:
        return 0
    if len(hdr) < 0x20 or hdr[:8] != b"PS-X EXE":
        return 0
    t_addr, t_size = struct.unpack_from("<II", hdr, 0x18)
    if t_addr < PSX_RAM_START or t_size == 0 or (t_addr + t_size) >= PSX_RAM_LIMIT:
        return 0
    return (t_addr + t_size + 3) & ~3


def detect_overlay_base_addr(
    ovl_bytes: bytes,
    min_base: int = PSX_RAM_START,
    max_end: int = PSX_RAM_LIMIT,
) -> tuple[int | None, dict]:
    """Auto-detect a position-dependent PS1 MIPS overlay's load base address.

    Votes on candidate bases B = T - P where T is an absolute internal `jal` target
    in [min_base, max_end) and P is a local function prologue offset (`addiu $sp, $sp, -imm`
    or post-`jr $ra` entry). Returns (base_addr, stats) or (None, stats) if inconclusive.
    """
    n_bytes = len(ovl_bytes) & ~3
    if n_bytes < 64:
        return None, {"votes": 0, "second": 0, "coverage": 0.0, "jals": 0}
    max_base = max_end - n_bytes
    lo_base = max(PSX_RAM_START, (min_base + 3) & ~3)
    if lo_base > max_base:
        return None, {"votes": 0, "second": 0, "coverage": 0.0, "jals": 0}

    words = struct.unpack_from(f"<{n_bytes // 4}I", ovl_bytes, 0)
    prologues: list[int] = []
    jal_targets: set[int] = set()

    n_words = len(words)
    for idx, w in enumerate(words):
        op = w >> 26
        if op == 3:  # jal target
            target = 0x80000000 | ((w & 0x03FFFFFF) << 2)
            if lo_base <= target < max_end:
                jal_targets.add(target)
        # Function prologue: addiu $sp, $sp, -imm (0x27BD8000..0x27BDFFFF)
        if (w & 0xFFFF8000) == 0x27BD8000:
            prologues.append(idx * 4)
        elif idx >= 2 and words[idx - 2] == 0x03E00008 and w != 0:
            # Entry immediately after `jr $ra` + delay slot
            prologues.append(idx * 4)

    if len(jal_targets) < 4 or not prologues:
        return None, {"votes": 0, "second": 0, "coverage": 0.0, "jals": len(jal_targets)}

    votes: Counter[int] = Counter()
    for t in jal_targets:
        for p in prologues:
            cand = t - p
            if lo_base <= cand <= max_base:
                votes[cand] += 1

    if not votes:
        return None, {"votes": 0, "second": 0, "coverage": 0.0, "jals": len(jal_targets)}

    top = votes.most_common(2)
    best_base, best_votes = top[0]
    second_votes = top[1][1] if len(top) > 1 else 0
    in_range = sum(1 for t in jal_targets if best_base <= t < best_base + n_bytes)
    coverage = in_range / len(jal_targets)
    stats = {
        "votes": best_votes,
        "second": second_votes,
        "coverage": coverage,
        "jals": len(jal_targets),
    }

    # Strict consensus guard: require >= 8 prologue hits, >= 2x runner-up, and >= 40% internal JAL coverage.
    if best_votes >= 8 and best_votes >= second_votes * 2 and coverage >= 0.40:
        return best_base, stats
    return None, stats


def resolve_overlay_specs(exe_path: str, ovl_dir: str) -> list[tuple[str, str, str]]:
    """Resolve (overlay_name, hex_base_addr, note) for each Koudelka overlay on disk.

    Auto-detects PAL / NTSC-J / NTSC-U overlay load bases from the MIPS binaries,
    sharing a verified primary-slot base across BATTLE/CAPTURE/FIELD/GAMEEND/MOVIE.BIN,
    and falling back safely to the NTSC-U defaults if detection is inconclusive.
    """
    exe_end = read_psx_exe_end(exe_path)
    min_primary = exe_end if exe_end > PSX_RAM_START else PSX_RAM_START

    detected: dict[str, tuple[int, dict]] = {}
    sizes: dict[str, int] = {}

    # Pass 1: primary-slot overlays (BATTLE, FIELD, CAPTURE, GAMEEND, MOVIE)
    primary_votes: Counter[int] = Counter()
    for ovl_name, _default_hex in OVERLAY_SPECS:
        if ovl_name not in PRIMARY_SLOT_OVERLAYS:
            continue
        ovl_path = os.path.join(ovl_dir, ovl_name)
        if not os.path.isfile(ovl_path):
            continue
        with open(ovl_path, "rb") as f:
            raw = f.read()
        sizes[ovl_name] = len(raw)
        base, stats = detect_overlay_base_addr(raw, min_base=min_primary)
        if base is not None:
            detected[ovl_name] = (base, stats)
            primary_votes[base] += stats["votes"]

    shared_primary = primary_votes.most_common(1)[0][0] if primary_votes else None

    # Pass 2: secondary-slot overlay (EFFECT.BIN loads after BATTLE.BIN)
    for ovl_name, _default_hex in OVERLAY_SPECS:
        if ovl_name in PRIMARY_SLOT_OVERLAYS:
            continue
        ovl_path = os.path.join(ovl_dir, ovl_name)
        if not os.path.isfile(ovl_path):
            continue
        with open(ovl_path, "rb") as f:
            raw = f.read()
        sizes[ovl_name] = len(raw)
        min_sec = min_primary
        if shared_primary is not None and "BATTLE.BIN" in sizes:
            min_sec = max(min_sec, (shared_primary + sizes["BATTLE.BIN"] + 3) & ~3)
        base, stats = detect_overlay_base_addr(raw, min_base=min_sec)
        if base is not None:
            detected[ovl_name] = (base, stats)

    resolved: list[tuple[str, str, str]] = []
    for ovl_name, default_hex in OVERLAY_SPECS:
        ovl_path = os.path.join(ovl_dir, ovl_name)
        if not os.path.isfile(ovl_path):
            continue
        if ovl_name in detected:
            base, st = detected[ovl_name]
            note = f"auto-detected ({st['votes']} hits, {int(st['coverage'] * 100)}% JALs)"
            resolved.append((ovl_name, f"0x{base:08X}", note))
        elif ovl_name in PRIMARY_SLOT_OVERLAYS and shared_primary is not None:
            resolved.append((ovl_name, f"0x{shared_primary:08X}", "shared primary-slot base"))
        else:
            resolved.append((ovl_name, default_hex, "NTSC-U fallback"))
    return resolved


def portable_env() -> dict[str, str]:
    env = os.environ.copy()
    portable = os.path.join(REPO_ROOT, "tools", "portable")
    bins = [
        os.path.join(portable, "llvm-mingw", "bin"),
        os.path.join(portable, "cmake", "bin"),
        os.path.join(portable, "ninja"),
        os.path.join(portable, "python"),
        os.path.join(portable, "mingit", "cmd"),
        os.path.join(portable, "mingit", "usr", "bin"),
        os.path.join(portable, "busybox"),
    ]
    existing = [p for p in bins if os.path.isdir(p)]
    if existing:
        env["PATH"] = os.pathsep.join(existing) + os.pathsep + env.get("PATH", "")
    return env


def ensure_sdl2(env: dict[str, str]) -> None:
    ui.ensure_sdl2(REPO_ROOT)


def maybe_delete_koudelka_sources(
    discs: dict[int, dict],
    game_dir: str,
    delete_flag: bool | None,
    interactive: bool,
) -> None:
    if not discs:
        return
    if delete_flag is False:
        return
    # Never delete files located inside game_dir
    targets: list[str] = []
    game_abs = os.path.abspath(game_dir).lower()
    for info in discs.values():
        p = info.get("path", "")
        if not p or not os.path.isfile(p):
            continue
        p_abs = os.path.abspath(p)
        if p_abs.lower().startswith(game_abs + os.sep):
            continue
        targets.append(p_abs)
        cue = os.path.splitext(p_abs)[0] + ".cue"
        if os.path.isfile(cue):
            targets.append(cue)
    if not targets:
        return

    do_delete = bool(delete_flag)
    if delete_flag is None and interactive:
        ans = input("\n  Delete original Koudelka source .bin/.cue files now that virtual discs are verified? [y/N]: ").strip().lower()
        do_delete = ans in ("y", "yes")
    if not do_delete:
        return
    removed = 0
    for p in targets:
        try:
            os.remove(p)
            removed += 1
        except OSError as exc:
            print(f"  [warn] Could not remove {os.path.basename(p)}: {exc}")
    if removed:
        print(f"  Removed {removed} original Koudelka source file(s).")


def main(argv: list[str] | None = None) -> int:
    rec_jobs, _ = ui.recommended_compile_jobs()
    ap = argparse.ArgumentParser(description="Build & stage Koudelka (PS1, 4 discs) for Shadow Hearts: Nocturne.")
    ap.add_argument("--source", action="append", default=[], help="Folder containing Koudelka Disc 1..4 .bin/.cue files")
    ap.add_argument("--install-dir", default=None, help="Target install folder (default: saved install_config or repo root)")
    ap.add_argument("--jobs", type=int, default=rec_jobs, help=f"Parallel Ninja compile jobs (auto-recommended: {rec_jobs})")
    ap.add_argument("--non-interactive", action="store_true", help="Do not prompt for paths")
    ap.add_argument("--verify", action="store_true", help="Verify unpacked virtual disc sectors against source .bin files")
    ap.add_argument("--delete-sources", action="store_true", help="Delete source .bin/.cue images after bit-exact verification")
    ap.add_argument("--keep-sources", action="store_true", help="Keep source .bin/.cue images without prompting")
    ap.add_argument("--skip-app-check", action="store_true", help="Skip running-app prompt (already checked by caller)")
    ap.add_argument("--game-dll-only", action="store_true", help="Only build & stage games/koudelka/game.dll (skip shared engine build)")
    args = ap.parse_args(argv)

    overall_t0 = time.monotonic()
    install_dir = ui.resolve_install_dir(args.install_dir)
    game_dir = os.path.join(install_dir, "games", "koudelka")
    interactive = not args.non_interactive

    ui.print_banner(
        "Shadow Hearts: Nocturne — Koudelka (1898, PS1 NTSC-U, 4 Discs) Builder",
        f"Install folder: {install_dir}  |  Compile jobs: {args.jobs}",
    )

    if not args.skip_app_check:
        if not ui.ensure_apps_closed(
            ["Shadow Hearts Nocturne.exe", "nocturne_launcher.exe", "sh2launcher.exe", "nfg_psx.exe", "nocturne_psx.exe", "Koudelka.exe"],
            interactive=interactive,
        ):
            return ui.EXIT_USER_CANCELLED

    manifest_path = os.path.join(game_dir, "disc_files", "disc_manifest.tsv")
    exe_path = os.path.join(game_dir, "exe", "SLUS_010.51")
    unpacked_discs: dict[int, dict] = {}

    env = portable_env()
    if not args.game_dll_only:
        ensure_sdl2(env)
    cmake_exe = os.path.join(REPO_ROOT, "tools", "portable", "cmake", "bin", "cmake.exe")
    ninja_exe = os.path.join(REPO_ROOT, "tools", "portable", "ninja", "ninja.exe")
    clang_exe = os.path.join(REPO_ROOT, "tools", "portable", "llvm-mingw", "bin", "clang++.exe")

    os.makedirs(BUILD_DIR, exist_ok=True)
    os.makedirs(GEN_DIR, exist_ok=True)
    ui.reset_foreign_build_dir(BUILD_DIR, REPO_ROOT)  # a copied/moved checkout: CMake would refuse the old cache

    cmake_common = [
        cmake_exe, "-S", REPO_ROOT, "-B", BUILD_DIR, "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=Release",
        f"-DCMAKE_MAKE_PROGRAM={ninja_exe}".replace("\\", "/"),
        f"-DCMAKE_CXX_COMPILER={clang_exe}".replace("\\", "/"),
    ]

    if os.path.isfile(manifest_path) and os.path.isfile(exe_path) and not args.source:
        ui.print_section(f"[1/4] 4-disc virtual folder already prepared: {os.path.join(game_dir, 'disc_files')}")
    else:
        ui.print_section("[1/4] Locating & unpacking Koudelka Discs 1-4 (.bin/.cue/.chd -> deduplicated virtual discs)...")
        search = list(args.source) + [game_dir] + koudelka_prepare.DEFAULT_SEARCH_DIRS
        discs = koudelka_prepare.find_koudelka_discs(search)
        if len(discs) < 4 and interactive:
            missing = [d for d in (1, 2, 3, 4) if d not in discs]
            print(f"  Could not auto-locate Disc(s) {missing}.")
            choice = input("  Press [B] to browse for folder, or paste folder path containing Disc 1-4 .bin/.cue/.chd: ").strip().strip('"')
            if choice.lower() == "b":
                choice = ui.pick_folder_dialog("Select folder containing Koudelka Disc 1-4 .bin/.cue/.chd files")
            if choice:
                discs = koudelka_prepare.find_koudelka_discs([choice] + search)
        if len(discs) < 4:
            missing = [d for d in (1, 2, 3, 4) if d not in discs]
            print(f"[ERROR] Missing Koudelka Disc(s) {missing}. Place all 4 discs (NTSC-U, PAL, or NTSC-J) in one folder and retry.")
            return 1
        chdunpack_exe = None
        if any(info.get("is_chd") or str(info.get("path", "")).lower().endswith(".chd") for info in discs.values()):
            ui.run_spinner_cmd(cmake_common + ["-DPSX_GENERATED="], "CMake (CHD)", "Configuring native chdunpack tool...", env=env)
            ui.run_ninja_with_progress([ninja_exe, "-C", BUILD_DIR, "-j", str(args.jobs), "chdunpack"], "chdunpack", env=env)
            cand = os.path.join(BUILD_DIR, "chdunpack.exe")
            if os.path.isfile(cand):
                chdunpack_exe = cand
        do_verify = args.verify or args.delete_sources
        koudelka_prepare.unpack_discs(discs, game_dir, verify=do_verify, chdunpack_exe=chdunpack_exe)
        unpacked_discs = discs

    ui.print_section("[2/4] Building nfg_psxrecomp & translating SLUS_010.51 + 6 Koudelka overlays -> C++20...")
    # Configure without PSX_GENERATED first so a fresh install with an empty generated/koudelka/
    # folder can build nfg_psxrecomp before psxgame has any .cpp units to compile.
    ui.run_spinner_cmd(
        cmake_common + ["-DPSX_GENERATED="],
        "CMake (Tools)",
        "Configuring nfg_psxrecomp build...",
        env=env,
    )
    ui.run_ninja_with_progress(
        [ninja_exe, "-C", BUILD_DIR, "-j", str(args.jobs), "nfg_psxrecomp"],
        "nfg_psxrecomp",
        env=env,
    )

    psxrecomp_exe = os.path.join(BUILD_DIR, "nfg_psxrecomp.exe")
    recomp_cmd = [psxrecomp_exe, exe_path, "--out", GEN_DIR, "--units", "16"]
    ovl_dir = os.path.join(game_dir, "exe", "overlays")
    for ovl_name, base_addr, note in resolve_overlay_specs(exe_path, ovl_dir):
        ovl_path = os.path.join(ovl_dir, ovl_name)
        print(f"  Overlay {ovl_name:<12} -> {base_addr} ({note})")
        recomp_cmd.extend(["--overlay", f"{ovl_path}:{base_addr}"])
    ui.run_spinner_cmd(
        recomp_cmd,
        "Translate",
        "Translating SLUS_010.51 + 6 overlays -> 16 C++20 units...",
        env=env,
        echo_stdout=True,
    )

    ui.print_section(f"[3/4] Compiling Koudelka game.dll (-j {args.jobs})...")
    ui.run_spinner_cmd(
        cmake_common + [f"-DPSX_GENERATED={GEN_DIR}".replace("\\", "/")],
        "CMake (Game)",
        "Configuring Koudelka game module...",
        env=env,
    )
    ui.run_ninja_with_progress(
        [ninja_exe, "-C", BUILD_DIR, "-j", str(args.jobs), "psx_game_dll"],
        "Koudelka Game DLL",
        env=env,
    )

    ui.print_section(f"[4/4] Staging games/koudelka/game.dll -> {install_dir}...")
    os.makedirs(game_dir, exist_ok=True)
    dll_src = os.path.join(BUILD_DIR, "game.dll")
    dll_dst = os.path.join(game_dir, "game.dll")
    if not os.path.isfile(dll_src):
        raise RuntimeError(f"Expected built game.dll not found: {dll_src}")
    shutil.copy2(dll_src, dll_dst)
    print(f"  Staged game module: {dll_dst}")

    try:
        import nocturne_mods
        nocturne_mods.ensure_mods_folders(install_dir, "koudelka")
    except Exception:
        pass

    if not args.game_dll_only:
        ui.build_and_stage_shared_engine(install_dir, args.jobs, targets=["nocturne_launcher", "nfg_psx"], env=env)

    # Clean up legacy per-game EXE after successful game.dll migration
    legacy_exe = os.path.join(game_dir, "Koudelka.exe")
    if os.path.isfile(legacy_exe) and os.path.isfile(dll_dst):
        try:
            os.remove(legacy_exe)
            print("  Migrated & cleaned up legacy games/koudelka/Koudelka.exe (now using shared engine + game.dll)")
        except OSError:
            pass

    del_flag = True if args.delete_sources else (False if args.keep_sources else None)
    maybe_delete_koudelka_sources(unpacked_discs, game_dir, del_flag, interactive=interactive)

    ui.print_banner(
        f"SUCCESS: Koudelka (4 Discs) ready in {ui.fmt_time(time.monotonic() - overall_t0)}!",
        f"Staged at: {dll_dst}",
    )
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"\n[ERROR] {exc}", file=sys.stderr)
        raise SystemExit(1)

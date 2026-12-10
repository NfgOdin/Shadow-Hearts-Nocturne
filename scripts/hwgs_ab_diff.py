#!/usr/bin/env python3
# Written by NFG.
"""A/B frame comparison harness: stock gs.wgsl vs NFG_HWGS=1 (Takeover) across PS2 titles."""

import argparse
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent

GAME_SPECS = {
    "sh1": ("sh1", "sh1"),
    "sh2-covenant": ("sh2-covenant", "sh2"),
    "sh3-ftnw": ("sh3-ftnw", "sh3"),
}

STATE_PRIORITY = ("slot_0.state", "slot_1.state", "autosave.state")


def read_ppm_rgb(path: Path) -> tuple[int, int, bytes]:
    """Decode a binary P6 PPM image into (width, height, raw RGB bytes)."""
    raw = path.read_bytes()
    pos = 0
    tokens: list[bytes] = []
    n = len(raw)
    while len(tokens) < 4 and pos < n:
        b = raw[pos : pos + 1]
        if b in (b" ", b"\t", b"\r", b"\n"):
            pos += 1
            continue
        if b == b"#":
            nl = raw.find(b"\n", pos)
            pos = n if nl < 0 else nl + 1
            continue
        end = pos
        while end < n and raw[end : end + 1] not in (b" ", b"\t", b"\r", b"\n", b"#"):
            end += 1
        tokens.append(raw[pos:end])
        pos = end
    if len(tokens) < 4 or tokens[0] != b"P6":
        raise ValueError(f"Unsupported PPM header in {path}: {tokens[:4]}")
    width = int(tokens[1])
    height = int(tokens[2])
    maxval = int(tokens[3])
    if maxval != 255:
        raise ValueError(f"Unsupported PPM maxval {maxval} in {path}")
    # Exactly one whitespace byte separates maxval from binary pixel data in P6
    pos += 1
    expected = width * height * 3
    pixels = raw[pos : pos + expected]
    if len(pixels) < expected:
        raise ValueError(f"Truncated PPM pixel payload in {path}: got {len(pixels)}, need {expected}")
    return width, height, pixels


def compare_rgb(ref_ppm: Path, hw_ppm: Path) -> dict:
    rw, rh, rbuf = read_ppm_rgb(ref_ppm)
    hw, hh, hbuf = read_ppm_rgb(hw_ppm)
    if (rw, rh) != (hw, hh):
        return {
            "dims_match": False,
            "ref_dims": f"{rw}x{rh}",
            "hw_dims": f"{hw}x{hh}",
        }
    n_px = rw * rh
    abs_sum = 0
    sq_sum = 0
    max_diff = 0
    gt2 = 0
    gt10 = 0
    r_sum = [0, 0, 0]
    h_sum = [0, 0, 0]
    for p in range(0, n_px * 3, 3):
        dr = abs(rbuf[p] - hbuf[p])
        dg = abs(rbuf[p + 1] - hbuf[p + 1])
        db = abs(rbuf[p + 2] - hbuf[p + 2])
        r_sum[0] += rbuf[p]
        r_sum[1] += rbuf[p + 1]
        r_sum[2] += rbuf[p + 2]
        h_sum[0] += hbuf[p]
        h_sum[1] += hbuf[p + 1]
        h_sum[2] += hbuf[p + 2]
        abs_sum += dr + dg + db
        sq_sum += dr * dr + dg * dg + db * db
        pm = max(dr, dg, db)
        if pm > max_diff:
            max_diff = pm
        if pm > 2:
            gt2 += 1
        if pm > 10:
            gt10 += 1

    return {
        "dims_match": True,
        "dims": f"{rw}x{rh}",
        "mae": abs_sum / (n_px * 3.0),
        "rmse": math.sqrt(sq_sum / (n_px * 3.0)),
        "max_diff": max_diff,
        "pct_gt2": 100.0 * gt2 / n_px,
        "pct_gt10": 100.0 * gt10 / n_px,
        "ref_mean": tuple(round(s / n_px, 1) for s in r_sum),
        "hw_mean": tuple(round(s / n_px, 1) for s in h_sum),
    }


def find_state_file(game_dir: Path) -> Path | None:
    states_dir = game_dir / "states"
    if not states_dir.is_dir():
        return None
    for name in STATE_PRIORITY:
        p = states_dir / name
        if p.is_file():
            return p
    for p in sorted(states_dir.glob("*.state")):
        if p.is_file():
            return p
    return None


def make_env(extra: dict[str, str]) -> dict[str, str]:
    env = os.environ.copy()
    engine_dir = REPO_ROOT / "engine"
    wgpu_bin = REPO_ROOT / "third_party" / "wgpu-native" / "lib"
    sdl_bin = REPO_ROOT / "third_party" / "sdl2" / "bin"
    env["PATH"] = f"{engine_dir};{wgpu_bin};{sdl_bin};{env.get('PATH', '')}"
    env.update(extra)
    return env


def probe_state_frame(exe: Path, game_id: str, game_dir: Path, state_file: Path) -> int:
    env = make_env({"PS2_THREADS": "0"})
    cmd = [
        str(exe),
        "--game",
        game_id,
        "--game-dir",
        str(game_dir),
        "--load-state",
        str(state_file),
        "--frames",
        "1",
    ]
    proc = subprocess.run(cmd, cwd=str(REPO_ROOT), env=env, capture_output=True, text=True)
    text = (proc.stderr or "") + "\n" + (proc.stdout or "")
    m = re.search(r"\[state\] loaded frame (\d+)", text)
    return int(m.group(1)) if m else 0


def parse_hwgs_stderr(text: str) -> dict:
    info = {
        "external_wgsl": "[nfg-hwgs] loaded external WGSL" in text,
        "validation_errors": 0,
        "summary_line": "",
        "fallback_line": "",
        "eligible_pct": None,
        "loads": None,
        "stores": None,
        "displays": None,
    }
    for line in text.splitlines():
        low = line.lower()
        if "validation error" in low or ("wgpu" in low and "error" in low) or ("shader" in low and "error" in low):
            info["validation_errors"] += 1
        if line.startswith("[nfg-hwgs] batches="):
            info["summary_line"] = line
            m = re.search(r"hw_eligible=\d+\s+\(([0-9.]+)%", line)
            if m:
                info["eligible_pct"] = float(m.group(1))
            for key in ("loads", "stores", "displays"):
                km = re.search(rf"{key}=(\d+)", line)
                if km:
                    info[key] = int(km.group(1))
        elif line.startswith("[nfg-hwgs] fallback breakdown:"):
            info["fallback_line"] = line
    return info


def run_capture(
    exe: Path,
    game_id: str,
    game_dir: Path,
    state_file: Path,
    abs_frames: int,
    abs_frame_at: int,
    out_dir: Path,
    env_extra: dict[str, str],
) -> tuple[int, str, float, Path | None]:
    out_dir.mkdir(parents=True, exist_ok=True)
    env = make_env(env_extra)
    cmd = [
        str(exe),
        "--game",
        game_id,
        "--game-dir",
        str(game_dir),
        "--load-state",
        str(state_file),
        "--frames",
        str(abs_frames),
        "--frames-dir",
        str(out_dir),
        "--frame-at",
        str(abs_frame_at),
    ]
    t0 = time.perf_counter()
    proc = subprocess.run(cmd, cwd=str(REPO_ROOT), env=env, capture_output=True, text=True)
    dt = time.perf_counter() - t0
    ppms = sorted(out_dir.glob("*.ppm"))
    picked = ppms[-1] if ppms else None
    combined_err = (proc.stderr or "") + ("\n" + proc.stdout if proc.stdout else "")
    return proc.returncode, combined_err, dt, picked


def main() -> int:
    ap = argparse.ArgumentParser(description="A/B frame diff between stock gs.wgsl and NFG_HWGS=1 takeover")
    ap.add_argument("--exe", default=str(REPO_ROOT / "build" / "dev" / "nfg_ps2.exe"))
    ap.add_argument("--games", default="sh1,sh2-covenant,sh3-ftnw")
    ap.add_argument("--frames", type=int, default=25)
    ap.add_argument("--frame-at", type=int, default=20)
    ap.add_argument("--scale", type=int, default=1)
    ap.add_argument("--wgsl-dir", default=str(REPO_ROOT / "runtime" / "src" / "gs" / "gpu"))
    ap.add_argument("--keep-frames", action="store_true")
    args = ap.parse_args()

    exe = Path(args.exe)
    if not exe.is_file():
        print(f"[ERR] Missing executable: {exe}", file=sys.stderr)
        return 1

    tmp_root = Path(tempfile.gettempdir()) / "nfg_hwgs_ab"
    if tmp_root.exists():
        shutil.rmtree(tmp_root, ignore_errors=True)
    tmp_root.mkdir(parents=True, exist_ok=True)

    requested = [g.strip() for g in args.games.split(",") if g.strip()]
    any_error = False
    try:
        print(f"NFG-HWGS A/B Baseline (scale={args.scale}x, rel_frames={args.frames}, rel_frame_at={args.frame_at})")
        print("-" * 112)
        for key in requested:
            if key not in GAME_SPECS:
                print(f"[WARN] Unknown game key '{key}', skipping.")
                continue
            folder, game_id = GAME_SPECS[key]
            game_dir = REPO_ROOT / "games" / folder
            dll_path = game_dir / "game.dll"
            state_file = find_state_file(game_dir)
            if not dll_path.is_file() or state_file is None:
                print(f"[SKIP] {folder}: missing game.dll or state file")
                continue

            base_frame = probe_state_frame(exe, game_id, game_dir, state_file)
            abs_frames = base_frame + args.frames
            abs_frame_at = base_frame + args.frame_at

            base_env = {"PS2_THREADS": "1", "PS2_SCALE": str(args.scale)}
            ref_env = {**base_env, "NFG_HWGS": "0", "NFG_HWGS_TAKEOVER": "0"}
            hw_env = {
                **base_env,
                "NFG_HWGS": "1",
                "NFG_HWGS_TAKEOVER": "1",
                "NFG_WGSL_DIR": str(Path(args.wgsl_dir).resolve()),
            }

            ref_rc, ref_err, ref_dt, ref_ppm = run_capture(
                exe, game_id, game_dir, state_file, abs_frames, abs_frame_at, tmp_root / folder / "ref", ref_env
            )
            hw_rc, hw_err, hw_dt, hw_ppm = run_capture(
                exe, game_id, game_dir, state_file, abs_frames, abs_frame_at, tmp_root / folder / "hwgs", hw_env
            )
            hw_info = parse_hwgs_stderr(hw_err)

            if ref_rc != 0 or hw_rc != 0 or ref_ppm is None or hw_ppm is None:
                any_error = True
                print(
                    f"[FAIL] {folder} ({state_file.name}, base={base_frame}): "
                    f"ref_rc={ref_rc} hw_rc={hw_rc} ref_ppm={bool(ref_ppm)} hw_ppm={bool(hw_ppm)}"
                )
                if ref_ppm is None or ref_rc != 0:
                    print("  ref stderr tail:\n  " + "\n  ".join(ref_err.strip().splitlines()[-8:]))
                if hw_ppm is None or hw_rc != 0:
                    print("  hw stderr tail:\n  " + "\n  ".join(hw_err.strip().splitlines()[-8:]))
                continue

            if hw_info["validation_errors"] > 0:
                any_error = True

            diff = compare_rgb(ref_ppm, hw_ppm)
            if not diff.get("dims_match", False):
                any_error = True
                print(f"[DIFF-ERR] {folder}: dimension mismatch ref={diff.get('ref_dims')} hw={diff.get('hw_dims')}")
                continue

            elig = f"{hw_info['eligible_pct']:.2f}%" if hw_info["eligible_pct"] is not None else "n/a"
            print(
                f"{folder:13s} | state={state_file.name:14s} (f{base_frame}->{abs_frame_at}) | {diff['dims']:9s} | "
                f"MAE={diff['mae']:5.2f} RMSE={diff['rmse']:5.2f} max={diff['max_diff']:3d} | "
                f">2:{diff['pct_gt2']:5.1f}% >10:{diff['pct_gt10']:5.1f}% | "
                f"elig={elig:7s} val_err={hw_info['validation_errors']} ext_wgsl={hw_info['external_wgsl']} | "
                f"t_ref={ref_dt:.2f}s t_hw={hw_dt:.2f}s"
            )
            print(f"              ref_mean={diff['ref_mean']} hw_mean={diff['hw_mean']}")
            if hw_info["summary_line"]:
                print(f"              {hw_info['summary_line']}")
            if hw_info["fallback_line"]:
                print(f"              {hw_info['fallback_line']}")
            if hw_info["validation_errors"] > 0:
                for line in hw_err.splitlines():
                    low = line.lower()
                    if "validation error" in low or ("wgpu" in low and "error" in low) or ("shader" in low and "error" in low):
                        print(f"              [WGPU-ERR] {line}")
        print("-" * 112)
        if args.keep_frames:
            print(f"Kept captured frames in: {tmp_root}")
    finally:
        if not args.keep_frames and tmp_root.exists():
            shutil.rmtree(tmp_root, ignore_errors=True)
    return 1 if any_error else 0


if __name__ == "__main__":
    raise SystemExit(main())

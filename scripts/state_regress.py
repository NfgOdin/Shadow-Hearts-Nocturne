#!/usr/bin/env python3
# Written by NFG.
"""Save state regression runner for all four games.

Loads every save state you have, runs it for a while with your own settings, and measures
what came out: did it crash, what the picture looked like at a few points, how loud the
sound was, how fast it ran. `record` keeps those numbers as the baseline; `check` runs again
and says what changed.

    python scripts/state_regress.py record                 # all games, all states
    python scripts/state_regress.py check --games sh2-covenant --slots 0,autosave
    python scripts/state_regress.py list

Settings come from the player's files, never defaults:
  Koudelka  reads games/koudelka/keys.ini itself (headless run, nothing is written there).
  PS2 games only read keys.ini with a window open, so they run windowed with a temp copy of
            games/<slug>/keys.ini (adaptive_scale forced off, so the scale can't drift), and
            with the same environment the launcher sets from launcher.ini and keys.ini.
Every run gets a fresh temp memory card and quick folder. Driver shader caches go to
regress/cache so the game folders stay untouched apart from the engine's own logs.

Baselines and reports live in regress/ (gitignored). They hold frame hashes and numbers
taken from the player's games, so they never get committed. Koudelka is measured only
through the engine's numeric telemetry; no Koudelka frame is ever written out.

Results per state:
  PASS     every checkpoint picture is identical to the baseline
  NOISE    pictures differ, but only by tiny amounts (known MSAA blending noise and so on)
  CHANGED  pictures differ more than noise, but nothing is black, missing or silent
  FAIL     crash, missing checkpoints, wrong picture size, black or silent where it wasn't,
           validation errors, or a large picture difference
`check` exits 1 when any state FAILs (or CHANGEs, with --strict).
"""

from __future__ import annotations

import argparse
import array
import datetime as _dt
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import wave
from dataclasses import dataclass, field
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent

# slug -> (engine, --game id for nfg_ps2)
GAMES: dict[str, tuple[str, str]] = {
    "koudelka": ("psx", ""),
    "sh1": ("ps2", "sh1"),
    "sh2-covenant": ("ps2", "sh2"),
    "sh3-ftnw": ("ps2", "sh3"),
}

DEFAULT_CHECKPOINTS = (30, 120, 300, 600)
GRID_W, GRID_H = 32, 24          # block means kept per PS2 picture
SAMPLE_STEP = 4                  # read every 4th pixel on both axes for the block means

# Tolerances. Picked from measured noise: MSAA 4x blending differs by one level on a few
# hundred pixels between runs (see .knowledge nfg-hwgs.md), far under these.
GRID_NOISE_MAX = 3.0             # largest block mean difference still called noise
GRID_FAIL_MAX = 24.0             # any block this far off is a real change in the picture
GRID_FAIL_MEAN = 4.0             # or the whole picture this far off on average
PSX_NOISE_LUMA = 0.5             # Koudelka: telemetry means only, no blocks
PSX_FAIL_LUMA = 6.0
PSX_FAIL_RGB = 8.0
BLACK_PCT = 1.0                  # under this much non-black is a black screen
SILENT_RMS = 0.002
SLOWER_WARN = 0.80               # fps under 80% of the baseline is worth a warning


# ---------------------------------------------------------------------------------------------
# Settings, mirrored from the launcher


def parse_ini(text: str) -> dict[str, str]:
    """keys.ini / launcher.ini: `key = value` lines, ; and # comments, [sections] ignored."""
    out: dict[str, str] = {}
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line[0] in ";#[":
            continue
        if "=" not in line:
            continue
        k, v = line.split("=", 1)
        v = v.split(";", 1)[0].split("#", 1)[0].strip()
        out[k.strip().lower()] = v
    return out


def ini_bool(ini: dict[str, str], key: str, default: bool) -> bool:
    v = ini.get(key)
    if v is None:
        return default
    v = v.strip().lower()
    if v in ("1", "on", "true", "yes", "enabled"):
        return True
    if v in ("0", "off", "false", "no", "disabled"):
        return False
    return default


def launcher_env(launcher_ini: dict[str, str], keys: dict[str, str]) -> dict[str, str]:
    """The variables launcher/launcher_app.cpp (launch_game_with_args) sets before starting a PS2 game."""
    beta = ini_bool(launcher_ini, "experimental_beta", False)
    hwgs = beta and ini_bool(keys, "nfg_hwgs", False)
    try:
        msaa = int(keys.get("nfg_hwgs_msaa", "1"))
    except ValueError:
        msaa = 1
    try:
        budget = max(0, min(8192, int(keys.get("vram_budget", "0"))))
    except ValueError:
        budget = 0
    env = {
        "NOCTURNE_LANG": launcher_ini.get("ui_language", "") or "en",
        "PS2_ACTIVE_MODS": keys.get("active_mods", "") if beta else "",
        "PS2_GPU_HW": "1" if beta and ini_bool(keys, "hw_rasterizer", False) else "0",
        "NFG_HWGS": "1" if hwgs else "0",
        "NFG_HWGS_TAKEOVER": "1" if hwgs else "0",
        "NFG_HWGS_MSAA": (str(msaa) if msaa in (2, 4) else "1") if hwgs else "1",
        "PS2_GPU_HW_DUAL": "1" if beta and ini_bool(keys, "dual_source_blend", True) else "0",
        "PS2_VRAM_GUARD": "1" if beta and ini_bool(keys, "vram_guard", True) else "0",
        "PS2_TEX_HOT_RELOAD": "1" if beta and ini_bool(keys, "tex_hot_reload", False) else "0",
        "PS2_GPU_SUBMIT_THREAD": "1" if ini_bool(keys, "gpu_submit_thread", True) else "0",
    }
    if budget > 0:
        env["PS2_VRAM_BUDGET_MB"] = str(budget)
    return env


def force_ini_value(text: str, key: str, value: str) -> str:
    """Set key = value in an ini text, replacing an existing line or appending one."""
    pat = re.compile(rf"^(\s*){re.escape(key)}\s*=.*$", re.IGNORECASE | re.MULTILINE)
    if pat.search(text):
        return pat.sub(lambda m: f"{m.group(1)}{key} = {value}", text, count=1)
    return text.rstrip("\r\n") + f"\n{key} = {value}\n"


def parse_overrides(specs: list[str]) -> dict[str, str]:
    """--set KEY=VALUE arguments as a dict, later ones winning."""
    out: dict[str, str] = {}
    for spec in specs:
        k, sep, v = spec.partition("=")
        if not sep or not k.strip():
            raise ValueError(f"--set wants KEY=VALUE, got {spec!r}")
        out[k.strip()] = v.strip()
    return out


def settings_digest(*parts: str) -> str:
    h = hashlib.sha1()
    for p in parts:
        h.update(p.encode("utf-8", "replace"))
        h.update(b"\0")
    return h.hexdigest()[:16]


# ---------------------------------------------------------------------------------------------
# Measuring pictures and sound


def read_ppm(raw: bytes) -> tuple[int, int, bytes]:
    """Binary P6 PPM (what nfg_ps2 --frames-dir writes) -> (width, height, RGB bytes)."""
    tokens: list[bytes] = []
    pos, n = 0, len(raw)
    while len(tokens) < 4 and pos < n:
        c = raw[pos:pos + 1]
        if c in b" \t\r\n":
            pos += 1
            continue
        if c == b"#":
            nl = raw.find(b"\n", pos)
            pos = n if nl < 0 else nl + 1
            continue
        end = pos
        while end < n and raw[end:end + 1] not in (b" ", b"\t", b"\r", b"\n", b"#"):
            end += 1
        tokens.append(raw[pos:end])
        pos = end
    if len(tokens) < 4 or tokens[0] != b"P6" or tokens[3] != b"255":
        raise ValueError(f"not an 8-bit P6 PPM: {tokens[:4]}")
    w, h = int(tokens[1]), int(tokens[2])
    pix = raw[pos + 1:pos + 1 + w * h * 3]
    if len(pix) != w * h * 3:
        raise ValueError("truncated PPM")
    return w, h, pix


def picture_metrics(w: int, h: int, pix: bytes) -> dict:
    """Exact hash, non-black %, mean luma and RGB, and a GRID_W x GRID_H grid of block means.

    Block means come from every SAMPLE_STEP-th pixel on both axes: plenty to see a missing
    character or a wrong colour, cheap enough in plain Python for a 4x picture.
    """
    sums = [[0, 0, 0, 0] for _ in range(GRID_W * GRID_H)]   # r, g, b, count
    tot_r = tot_g = tot_b = tot_n = nonblack = 0
    stride = w * 3
    step3 = SAMPLE_STEP * 3
    xs = list(range(0, w, SAMPLE_STEP))
    col_block = [min(GRID_W - 1, x * GRID_W // w) for x in xs]
    for y in range(0, h, SAMPLE_STEP):
        row = pix[y * stride:(y + 1) * stride]
        rs, gs, bs = row[0::step3], row[1::step3], row[2::step3]
        by = min(GRID_H - 1, y * GRID_H // h) * GRID_W
        for i, bx in enumerate(col_block):
            r, g, b = rs[i], gs[i], bs[i]
            s = sums[by + bx]
            s[0] += r
            s[1] += g
            s[2] += b
            s[3] += 1
            if r > 8 or g > 8 or b > 8:
                nonblack += 1
        tot_r += sum(rs)
        tot_g += sum(gs)
        tot_b += sum(bs)
        tot_n += len(rs)
    tot_n = max(tot_n, 1)
    grid = []
    for r, g, b, c in sums:
        c = max(c, 1)
        grid.append([round(r / c, 2), round(g / c, 2), round(b / c, 2)])
    mr, mg, mb = tot_r / tot_n, tot_g / tot_n, tot_b / tot_n
    return {
        "hash": hashlib.blake2b(pix, digest_size=12).hexdigest(),
        "w": w,
        "h": h,
        "nonblack": round(100.0 * nonblack / tot_n, 2),
        "luma": round(0.299 * mr + 0.587 * mg + 0.114 * mb, 2),
        "rgb": [round(mr, 2), round(mg, 2), round(mb, 2)],
        "grid": grid,
    }


def wav_rms(path: Path) -> float | None:
    """RMS of a 16-bit PCM WAV, 0..1. None when there is no usable file."""
    try:
        with wave.open(str(path), "rb") as wf:
            if wf.getsampwidth() != 2:
                return None
            data = wf.readframes(wf.getnframes())
    except (OSError, wave.Error, EOFError):
        return None
    samples = array.array("h")
    samples.frombytes(data[:len(data) - (len(data) % 2)])
    if sys.byteorder != "little":
        samples.byteswap()
    if not samples:
        return 0.0
    acc = sum(s * s for s in samples)
    return round((acc / len(samples)) ** 0.5 / 32768.0, 5)


# ---------------------------------------------------------------------------------------------
# Reading the engines' logs

PSX_TELEM = re.compile(
    r"\[telem f=\s*(\d+) t=\s*(\d+)ms\].*?rms=([0-9.]+) spu=(\d+) nb=\s*([0-9.]+)% luma=\s*([0-9.]+) "
    r"rgb=\(\s*([0-9.]+),\s*([0-9.]+),\s*([0-9.]+)\) hash=([0-9A-Fa-f]+) (\d+)x(\d+) (\S+)")
PSX_DONE = re.compile(r"\[koudelka-headless\] ran (\d+) frames in ([0-9.]+) ms \(([0-9.]+) fps\)")
STATE_FRAME = re.compile(r"\[state\] loaded frame (\d+)")
HWGS_ELIGIBLE = re.compile(r"hw_eligible=\d+ \(([0-9.]+)%")
HWGS_FALLBACK = re.compile(r"\| fallback=(\d+) \|")


def parse_psx_log(text: str, checkpoints: list[int]) -> dict:
    """Checkpoint metrics, sound and speed from nfg_psx --headless --telemetry output."""
    frames: dict[str, dict] = {}
    rms_values: list[float] = []
    renderer = ""
    last_f = last_t = 0
    for m in PSX_TELEM.finditer(text):
        f = int(m.group(1))
        last_f, last_t = f, int(m.group(2))
        rms_values.append(float(m.group(3)))
        renderer = m.group(13)
        if f in checkpoints:
            frames[str(f)] = {
                "hash": m.group(10).upper(),
                "w": int(m.group(11)),
                "h": int(m.group(12)),
                "nonblack": float(m.group(5)),
                "luma": float(m.group(6)),
                "rgb": [float(m.group(7)), float(m.group(8)), float(m.group(9))],
            }
    done = PSX_DONE.search(text)
    return {
        "frames": frames,
        "audio_rms": round(sum(rms_values) / len(rms_values), 5) if rms_values else None,
        # The engine's own fps divides the state's total frame count, so time the frames we ran instead.
        "fps": round(last_f * 1000.0 / last_t, 1) if last_t > 0 else None,
        "finished": done is not None,
        "renderer": renderer,
    }


def parse_ps2_log(text: str) -> dict:
    """Hardware GS figures and error counts from an nfg_ps2 run."""
    info: dict = {"validation_errors": 0, "hwgs_eligible": None, "hwgs_fallback": None, "hwgs_line": ""}
    for line in text.splitlines():
        low = line.lower()
        if "validation error" in low:
            info["validation_errors"] += 1
        if line.startswith("[nfg-hwgs] batches="):
            info["hwgs_line"] = line.strip()
            m = HWGS_ELIGIBLE.search(line)
            if m:
                info["hwgs_eligible"] = float(m.group(1))
            m = HWGS_FALLBACK.search(line)
            if m:
                info["hwgs_fallback"] = int(m.group(1))
    m = STATE_FRAME.search(text)
    info["state_frame"] = int(m.group(1)) if m else None
    return info


def parse_frame_log(text: str, first_frame: int) -> dict:
    """PS2_FRAME_LOG table (host/window.cpp FrameLog) -> speed figures from first_frame on.

    wall_ms is the time between shown frames, so a windowed run that keeps up reads about
    16.7 ms; slow_frames counts the ones over 25 ms, the hitches a player would notice.
    """
    walls, cpus = [], []
    for line in text.splitlines()[1:]:
        parts = line.split()
        if len(parts) < 3:
            continue
        try:
            frame, wall, cpu = int(parts[0]), float(parts[1]), float(parts[2])
        except ValueError:
            continue
        if frame >= first_frame:
            walls.append(wall)
            cpus.append(cpu)
    if not walls:
        return {"fps": None, "p95_ms": None, "cpu_ms": None, "slow_frames": None}
    ordered = sorted(walls)
    mean = sum(walls) / len(walls)
    return {
        "fps": round(1000.0 / mean, 1) if mean > 0 else None,
        "p95_ms": round(ordered[min(len(ordered) - 1, int(len(ordered) * 0.95))], 2),
        "cpu_ms": round(sum(cpus) / len(cpus), 2),
        "slow_frames": sum(1 for w in walls if w > 25.0),
    }


# ---------------------------------------------------------------------------------------------
# Comparing a run with its baseline

RANK = {"PASS": 0, "NOISE": 1, "CHANGED": 2, "FAIL": 3}


def worst(a: str, b: str) -> str:
    return a if RANK[a] >= RANK[b] else b


def compare_frame(base: dict, cur: dict | None) -> tuple[str, str]:
    """One checkpoint picture against its baseline -> (verdict, reason)."""
    if cur is None:
        return "FAIL", "checkpoint missing (the run stopped early?)"
    if (base["w"], base["h"]) != (cur["w"], cur["h"]):
        return "FAIL", f"size {cur['w']}x{cur['h']}, was {base['w']}x{base['h']}"
    if base["hash"] == cur["hash"]:
        return "PASS", ""
    if base["nonblack"] >= 10.0 and cur["nonblack"] < BLACK_PCT:
        return "FAIL", f"black screen (non-black {cur['nonblack']}%, was {base['nonblack']}%)"
    if "grid" in base and "grid" in cur and len(base["grid"]) == len(cur["grid"]):
        diffs = [max(abs(a - b) for a, b in zip(ba, ca)) for ba, ca in zip(base["grid"], cur["grid"])]
        mx, mean = max(diffs), sum(diffs) / len(diffs)
        reason = f"block diff max {mx:.1f}, mean {mean:.2f}"
        if mx >= GRID_FAIL_MAX or mean >= GRID_FAIL_MEAN:
            return "FAIL", reason
        if mx <= GRID_NOISE_MAX:
            return "NOISE", reason
        return "CHANGED", reason
    dl = abs(base["luma"] - cur["luma"])
    drgb = max(abs(a - b) for a, b in zip(base["rgb"], cur["rgb"]))
    reason = f"luma {dl:.2f} off, rgb {drgb:.2f} off"
    if dl >= PSX_FAIL_LUMA or drgb >= PSX_FAIL_RGB:
        return "FAIL", reason
    if dl <= PSX_NOISE_LUMA and drgb <= PSX_NOISE_LUMA:
        return "NOISE", reason
    return "CHANGED", reason


def compare_run(base: dict, cur: dict) -> dict:
    """A whole state run against its baseline -> verdict, reasons and warnings."""
    verdict, reasons, warnings = "PASS", [], []
    if cur.get("exit_code") != 0:
        verdict = "FAIL"
        reasons.append(f"exit code {cur.get('exit_code')}")
    if cur.get("validation_errors", 0) > 0:
        verdict = "FAIL"
        reasons.append(f"{cur['validation_errors']} GPU validation errors")
    for f, bf in sorted(base.get("frames", {}).items(), key=lambda kv: int(kv[0])):
        v, why = compare_frame(bf, cur.get("frames", {}).get(f))
        verdict = worst(verdict, v)
        if v != "PASS":
            reasons.append(f"+{f}: {v} {why}".rstrip())
    b_rms, c_rms = base.get("audio_rms"), cur.get("audio_rms")
    if b_rms is not None and b_rms > SILENT_RMS * 5:
        if c_rms is None or c_rms < SILENT_RMS:
            verdict = "FAIL"
            reasons.append(f"silent (rms {c_rms}, was {b_rms})")
        elif not 0.5 <= c_rms / b_rms <= 2.0:
            warnings.append(f"loudness {c_rms} vs {b_rms}")
    b_fps, c_fps = base.get("fps"), cur.get("fps")
    if b_fps and c_fps and c_fps < b_fps * SLOWER_WARN:
        warnings.append(f"slower: {c_fps:.1f} fps, was {b_fps:.1f}")
    b_sl, c_sl = base.get("slow_frames"), cur.get("slow_frames")
    if b_sl is not None and c_sl is not None and c_sl > max(b_sl * 2, b_sl + 5):
        warnings.append(f"{c_sl} slow frames over 25 ms, were {b_sl}")
    b_fb, c_fb = base.get("hwgs_fallback"), cur.get("hwgs_fallback")
    if b_fb is not None and c_fb is not None and c_fb > max(1000, b_fb * 1.5):
        warnings.append(f"Hardware GS fallbacks {c_fb}, were {b_fb}")
    if base.get("settings") and cur.get("settings") and base["settings"] != cur["settings"]:
        warnings.append("settings changed since the baseline (keys.ini or launcher.ini): re-record to compare like for like")
    return {"verdict": verdict, "reasons": reasons, "warnings": warnings}


# ---------------------------------------------------------------------------------------------
# Running the engines


@dataclass
class Job:
    slug: str
    state: Path
    label: str


@dataclass
class Ctx:
    root: Path
    engine_dir: Path
    store: Path
    checkpoints: list[int]
    timeout: int
    verbose: bool
    keep_frames: bool
    report_dir: Path | None = None
    launcher_ini: dict[str, str] = field(default_factory=dict)
    launcher_text: str = ""
    overrides: dict[str, str] = field(default_factory=dict)  # --set: keys.ini values changed for these runs


def state_label(p: Path) -> str:
    m = re.fullmatch(r"slot_(\d+)", p.stem)
    return m.group(1) if m else p.stem


def find_jobs(root: Path, games: list[str], slots: set[str] | None) -> list[Job]:
    jobs = []
    for slug in games:
        sdir = root / "games" / slug / "states"
        if not sdir.is_dir():
            continue
        for p in sorted(sdir.glob("*.state"), key=lambda q: (not q.stem.startswith("slot_"), q.stem)):
            lab = state_label(p)
            if slots is None or lab in slots:
                jobs.append(Job(slug, p, lab))
    return jobs


def base_env(ctx: Ctx, slug: str) -> dict[str, str]:
    env = os.environ.copy()
    extra = [ctx.engine_dir, ctx.root, ctx.root / "engine",
             REPO_ROOT / "third_party" / "wgpu-native" / "lib", REPO_ROOT / "third_party" / "sdl2" / "bin"]
    env["PATH"] = os.pathsep.join(str(p) for p in extra if p.is_dir()) + os.pathsep + env.get("PATH", "")
    cache = ctx.store / "cache" / "shader_cache" / slug
    cache.mkdir(parents=True, exist_ok=True)
    for k in ("NOCTURNE_SHADER_CACHE_DIR", "__GL_SHADER_DISK_CACHE_PATH", "MESA_SHADER_CACHE_DIR"):
        env[k] = str(cache)
    env["PS2_NO_BEEP"] = "1"
    return env


def run_proc(cmd: list[str], env: dict[str, str], timeout: int, cwd: Path) -> tuple[int, str, float]:
    t0 = time.perf_counter()
    try:
        p = subprocess.run(cmd, cwd=str(cwd), env=env, capture_output=True, text=True,
                           encoding="utf-8", errors="replace", timeout=timeout)
        code, out = p.returncode, (p.stdout or "") + "\n" + (p.stderr or "")
    except subprocess.TimeoutExpired as e:
        out = (e.stdout or "") if isinstance(e.stdout, str) else ""
        code = -999
        out += f"\n[state-regress] timed out after {timeout} s"
    return code, out, time.perf_counter() - t0


def run_psx(ctx: Ctx, job: Job, tmp: Path) -> tuple[dict, str]:
    game_dir = ctx.root / "games" / job.slug
    keys_text = (game_dir / "keys.ini").read_text(encoding="utf-8", errors="replace") if (game_dir / "keys.ini").is_file() else ""
    if not keys_text:
        return {"exit_code": -1, "error": f"no keys.ini in {game_dir}: the engine would write defaults there, refusing"}, ""
    last = max(ctx.checkpoints)
    cmd = [str(ctx.engine_dir / "nfg_psx.exe"), "--game-dir", str(game_dir), "--headless",
           "--load-state", str(job.state), "--frames", str(last), "--telemetry", "30",
           "--memcard", str(tmp / "card1.mcr"), "--memcard2", str(tmp / "card2.mcr")]
    code, out, secs = run_proc(cmd, base_env(ctx, job.slug), ctx.timeout, ctx.root)
    res = parse_psx_log(out, ctx.checkpoints)
    res.update({"exit_code": code, "seconds": round(secs, 1), "validation_errors": 0,
                "settings": settings_digest(keys_text)})
    return res, out


def run_ps2(ctx: Ctx, job: Job, tmp: Path) -> tuple[dict, str]:
    _, game_id = GAMES[job.slug]
    game_dir = ctx.root / "games" / job.slug
    keys_path = game_dir / "keys.ini"
    if not keys_path.is_file():
        return {"exit_code": -1, "error": f"no keys.ini in {game_dir}"}, ""
    keys_text = keys_path.read_text(encoding="utf-8", errors="replace")
    keys = parse_ini(keys_text)
    quick = tmp / "quick"
    quick.mkdir()
    run_keys = force_ini_value(keys_text, "adaptive_scale", "off")
    for k, v in ctx.overrides.items():
        run_keys = force_ini_value(run_keys, k, v)
    keys = parse_ini(run_keys)
    (quick / "keys.ini").write_text(run_keys, encoding="utf-8")
    env = base_env(ctx, job.slug)
    env.update(launcher_env(ctx.launcher_ini, keys))
    env["PS2_KEYS"] = str(quick / "keys.ini")
    exe = str(ctx.engine_dir / "nfg_ps2.exe")
    common = [exe, "--game", game_id, "--game-dir", str(game_dir), "--load-state", str(job.state),
              "--memcard", str(tmp / "memcard.ps2"), "--quick-dir", str(quick)]

    # The state remembers its frame number and --frames / --frame-at count from frame 0, so ask first.
    code, out, _ = run_proc(common + ["--frames", "1"], env, ctx.timeout, ctx.root)
    start = parse_ps2_log(out)["state_frame"]
    if start is None:
        return {"exit_code": code if code else -2, "error": "could not read the state's frame number"}, out
    frames_dir = tmp / "frames"
    frames_dir.mkdir()
    wav = tmp / "sound.wav"
    env["PS2_DUMP_AUDIO"] = str(wav)
    frame_log = tmp / "frame_log.txt"
    env["PS2_FRAME_LOG"] = str(frame_log)
    cmd = common + ["--window", "--frames", str(start + max(ctx.checkpoints)), "--frames-dir", str(frames_dir)]
    for c in ctx.checkpoints:
        cmd += ["--frame-at", str(start + c)]
    code, out, secs = run_proc(cmd, env, ctx.timeout, ctx.root)
    info = parse_ps2_log(out)
    frames = {}
    for c in ctx.checkpoints:
        p = frames_dir / f"frame_{start + c:05d}.ppm"
        if p.is_file():
            w, h, pix = read_ppm(p.read_bytes())
            frames[str(c)] = picture_metrics(w, h, pix)
            if ctx.keep_frames and ctx.report_dir:
                dst = ctx.report_dir / "frames" / f"{job.slug}_{job.label}_{c:04d}.ppm"
                dst.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(p, dst)
    # Speed from the engine's own frame table, from +30 on so loading and shader builds don't count.
    speed = parse_frame_log(frame_log.read_text(encoding="utf-8", errors="replace") if frame_log.is_file() else "",
                            start + min(30, max(ctx.checkpoints)))
    res = {
        "exit_code": code,
        "seconds": round(secs, 1),
        **speed,
        "frames": frames,
        "audio_rms": wav_rms(wav),
        "validation_errors": info["validation_errors"],
        "hwgs_eligible": info["hwgs_eligible"],
        "hwgs_fallback": info["hwgs_fallback"],
        "hwgs_line": info["hwgs_line"],
        "start_frame": start,
        "env": {k: v for k, v in env.items() if k.startswith(("NFG_HWGS", "PS2_GPU", "PS2_VRAM", "PS2_ACTIVE"))},
        # the player's own keys.ini, plus any --set values, so baselines from before --set still match
        "settings": settings_digest(keys_text, ctx.launcher_text, *(f"{k}={v}" for k, v in sorted(ctx.overrides.items()))),
    }
    return res, out


def run_job(ctx: Ctx, job: Job) -> tuple[dict, str]:
    engine, _ = GAMES[job.slug]
    with tempfile.TemporaryDirectory(prefix="nfg_regress_") as td:
        tmp = Path(td)
        if engine == "psx":
            return run_psx(ctx, job, tmp)
        return run_ps2(ctx, job, tmp)


# ---------------------------------------------------------------------------------------------
# Baselines and reports


def baseline_path(ctx: Ctx, job: Job) -> Path:
    return ctx.store / "baselines" / job.slug / f"{job.label}.json"


def state_identity(p: Path) -> dict:
    st = p.stat()
    return {"size": st.st_size, "mtime": int(st.st_mtime)}


def git_head() -> str:
    try:
        return subprocess.run(["git", "rev-parse", "--short", "HEAD"], cwd=str(REPO_ROOT),
                              capture_output=True, text=True, timeout=10).stdout.strip()
    except (OSError, subprocess.SubprocessError):
        return ""


def summarize(res: dict) -> str:
    bits = []
    if res.get("fps"):
        bits.append(f"{res['fps']:.0f} fps")
    if res.get("slow_frames") is not None:
        bits.append(f"{res['slow_frames']} slow")
    if res.get("audio_rms") is not None:
        bits.append(f"rms {res['audio_rms']:.4f}")
    if res.get("hwgs_eligible") is not None:
        bits.append(f"HWGS {res['hwgs_eligible']:.1f}%")
    bits.append(f"{len(res.get('frames', {}))} pictures")
    return ", ".join(bits)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("command", choices=("record", "check", "list"))
    ap.add_argument("--games", default=",".join(GAMES), help="comma list of game folders (default: all four)")
    ap.add_argument("--slots", default="", help="comma list of slots, e.g. 0,3,autosave (default: every state)")
    ap.add_argument("--root", type=Path, default=REPO_ROOT, help="install root holding games/ and launcher.ini")
    ap.add_argument("--engine-dir", type=Path, default=REPO_ROOT / "build" / "engine",
                    help="folder with nfg_psx.exe and nfg_ps2.exe (default build/engine)")
    ap.add_argument("--store", type=Path, default=REPO_ROOT / "regress", help="baselines and reports (gitignored)")
    ap.add_argument("--checkpoints", default=",".join(map(str, DEFAULT_CHECKPOINTS)),
                    help="frames after the state to measure, multiples of 30 (default 30,120,300,600)")
    ap.add_argument("--timeout", type=int, default=600, help="seconds per run")
    ap.add_argument("--strict", action="store_true", help="check: CHANGED counts as a failure too")
    ap.add_argument("--keep-frames", action="store_true", help="keep PS2 checkpoint pictures in the report folder")
    ap.add_argument("--verbose", action="store_true", help="print each run's engine log on failure")
    ap.add_argument("--set", action="append", default=[], metavar="KEY=VALUE",
                    help="PS2: change one keys.ini setting in the temp copy for this run (e.g. scale=1); repeatable")
    a = ap.parse_args(argv)

    games = [g.strip() for g in a.games.split(",") if g.strip()]
    bad = [g for g in games if g not in GAMES]
    if bad:
        ap.error(f"unknown game folder(s): {', '.join(bad)}")
    checkpoints = sorted({int(c) for c in a.checkpoints.split(",") if c.strip()})
    if not checkpoints or any(c <= 0 or c % 30 for c in checkpoints):
        ap.error("checkpoints must be positive multiples of 30 (Koudelka reports every 30 frames)")
    slots = {s.strip() for s in a.slots.split(",") if s.strip()} or None
    root, store = a.root.resolve(), a.store.resolve()
    jobs = find_jobs(root, games, slots)

    if a.command == "list":
        for j in jobs:
            b = store / "baselines" / j.slug / f"{j.label}.json"
            print(f"{j.slug:13} {j.label:9} {'baseline' if b.is_file() else 'no baseline'}")
        return 0
    if not jobs:
        print("[state-regress] no save states found", file=sys.stderr)
        return 2
    for exe in ("nfg_psx.exe", "nfg_ps2.exe"):
        need = any(GAMES[j.slug][0] == ("psx" if "psx" in exe else "ps2") for j in jobs)
        if need and not (a.engine_dir / exe).is_file():
            print(f"[state-regress] {exe} not found in {a.engine_dir}", file=sys.stderr)
            return 2

    stamp = _dt.datetime.now().strftime("%Y%m%d-%H%M%S")
    report_dir = store / "reports" / f"{stamp}-{a.command}"
    report_dir.mkdir(parents=True, exist_ok=True)
    launcher_text = (root / "launcher.ini").read_text(encoding="utf-8", errors="replace") if (root / "launcher.ini").is_file() else ""
    try:
        overrides = parse_overrides(a.set)
    except ValueError as e:
        ap.error(str(e))
    ctx = Ctx(root, a.engine_dir.resolve(), store, checkpoints, a.timeout, a.verbose, a.keep_frames,
              report_dir, parse_ini(launcher_text), launcher_text, overrides)
    head = git_head()
    report = {"command": a.command, "commit": head, "engine_dir": str(ctx.engine_dir),
              "checkpoints": checkpoints, "states": []}
    counts = {"PASS": 0, "NOISE": 0, "CHANGED": 0, "FAIL": 0, "NEW": 0}
    print(f"[state-regress] {a.command}: {len(jobs)} states, checkpoints +{', +'.join(map(str, checkpoints))}, engine {ctx.engine_dir}")

    for j in jobs:
        res, log = run_job(ctx, j)
        res["state"] = state_identity(j.state)
        res["commit"] = head
        (report_dir / f"{j.slug}_{j.label}.log").write_text(log, encoding="utf-8")
        bpath = baseline_path(ctx, j)
        entry = {"game": j.slug, "slot": j.label, "result": res}
        if a.command == "record":
            ok = res.get("exit_code") == 0 and res.get("frames")
            if ok:
                bpath.parent.mkdir(parents=True, exist_ok=True)
                if bpath.is_file():
                    shutil.copy2(bpath, bpath.with_suffix(".prev.json"))
                bpath.write_text(json.dumps(res, indent=1), encoding="utf-8")
            verdict = "NEW" if ok else "FAIL"
            note = summarize(res) if ok else (res.get("error") or f"exit code {res.get('exit_code')}, {len(res.get('frames', {}))} pictures")
            entry["verdict"] = verdict
            counts[verdict] += 1
            print(f"  {verdict:7} {j.slug:13} {j.label:9} {note}")
        else:
            if not bpath.is_file():
                print(f"  {'-':7} {j.slug:13} {j.label:9} no baseline yet, run record first")
                continue
            base = json.loads(bpath.read_text(encoding="utf-8"))
            cmp = compare_run(base, res)
            if base.get("state") and base["state"] != res["state"]:
                cmp["warnings"].append("the save state file changed since the baseline: re-record it")
            if res.get("error"):
                cmp["reasons"].insert(0, res["error"])
            entry.update(cmp)
            counts[cmp["verdict"]] += 1
            print(f"  {cmp['verdict']:7} {j.slug:13} {j.label:9} {summarize(res)}")
            for r in cmp["reasons"]:
                print(f"            {r}")
            for w in cmp["warnings"]:
                print(f"            warning: {w}")
            if cmp["verdict"] == "FAIL" and a.verbose:
                print("\n".join(log.splitlines()[-40:]))
        report["states"].append(entry)

    (report_dir / "report.json").write_text(json.dumps(report, indent=1), encoding="utf-8")
    summary = ", ".join(f"{v} {k}" for k, v in counts.items() if v)
    print(f"[state-regress] {summary or 'nothing run'}. Report: {report_dir}")
    if a.command == "record":
        return 1 if counts["FAIL"] else 0
    failed = counts["FAIL"] + (counts["CHANGED"] if a.strict else 0)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())

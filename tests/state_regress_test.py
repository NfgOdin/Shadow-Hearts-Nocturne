#!/usr/bin/env python3
"""Disc-free tests for scripts/state_regress.py: settings, measuring, log parsing and verdicts."""

import struct
import sys
import tempfile
import wave
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts"))
import state_regress as sr  # noqa: E402


def ppm(w: int, h: int, fill) -> bytes:
    pix = bytearray()
    for y in range(h):
        for x in range(w):
            pix += bytes(fill(x, y))
    return f"P6\n{w} {h}\n255\n".encode() + bytes(pix)


def test_launcher_env_mirrors_launcher() -> None:
    keys = sr.parse_ini("; comment\n[video]\nnfg_hwgs = on ; inline\nnfg_hwgs_msaa = 4\nvram_budget = 3000\n")
    on = sr.launcher_env({"experimental_beta": "on"}, keys)
    assert on["NFG_HWGS"] == "1" and on["NFG_HWGS_TAKEOVER"] == "1" and on["NFG_HWGS_MSAA"] == "4", on
    assert on["PS2_GPU_HW_DUAL"] == "1" and on["PS2_VRAM_GUARD"] == "1" and on["PS2_GPU_SUBMIT_THREAD"] == "1", on
    assert on["PS2_VRAM_BUDGET_MB"] == "3000", on
    off = sr.launcher_env({"experimental_beta": "off"}, keys)
    # With Beta off the launcher turns every Beta switch off, Hardware GS and its MSAA included.
    assert off["NFG_HWGS"] == "0" and off["NFG_HWGS_MSAA"] == "1" and off["PS2_VRAM_GUARD"] == "0", off
    odd = sr.launcher_env({"experimental_beta": "on"}, sr.parse_ini("nfg_hwgs = on\nnfg_hwgs_msaa = 8\n"))
    assert odd["NFG_HWGS_MSAA"] == "1", odd


def test_force_ini_value() -> None:
    assert sr.force_ini_value("a = 1\nadaptive_scale = on\n", "adaptive_scale", "off") == "a = 1\nadaptive_scale = off\n"
    assert sr.force_ini_value("a = 1", "adaptive_scale", "off") == "a = 1\nadaptive_scale = off\n"


def test_parse_overrides() -> None:
    assert sr.parse_overrides([]) == {}
    assert sr.parse_overrides(["scale=1", " nfg_hwgs = on ", "scale=4"]) == {"scale": "4", "nfg_hwgs": "on"}
    assert sr.parse_overrides(["post_fx="]) == {"post_fx": ""}
    for bad in ("scale", "=1"):
        try:
            sr.parse_overrides([bad])
        except ValueError:
            continue
        raise AssertionError(f"{bad!r} should be refused")


def test_picture_metrics() -> None:
    w, h, pix = sr.read_ppm(ppm(64, 48, lambda x, y: (200, 100, 50) if x < 32 else (0, 0, 0)))
    m = sr.picture_metrics(w, h, pix)
    assert (m["w"], m["h"]) == (64, 48)
    assert abs(m["nonblack"] - 50.0) < 0.01, m["nonblack"]
    assert m["grid"][0] == [200.0, 100.0, 50.0] and m["grid"][sr.GRID_W - 1] == [0.0, 0.0, 0.0]
    assert len(m["grid"]) == sr.GRID_W * sr.GRID_H
    again = sr.picture_metrics(*sr.read_ppm(ppm(64, 48, lambda x, y: (200, 100, 50) if x < 32 else (0, 0, 0))))
    assert again["hash"] == m["hash"]


def frame(**kw) -> dict:
    base = {"hash": "A", "w": 640, "h": 448, "nonblack": 80.0, "luma": 50.0, "rgb": [50.0, 50.0, 50.0]}
    base.update(kw)
    return base


def test_compare_frame_verdicts() -> None:
    grid = [[100.0, 100.0, 100.0]] * 4
    assert sr.compare_frame(frame(grid=grid), frame(grid=grid))[0] == "PASS"
    assert sr.compare_frame(frame(grid=grid), None)[0] == "FAIL"
    assert sr.compare_frame(frame(grid=grid), frame(hash="B", w=320, grid=grid))[0] == "FAIL"
    assert sr.compare_frame(frame(grid=grid), frame(hash="B", nonblack=0.2, grid=grid))[0] == "FAIL"
    one_level = [[101.0, 100.0, 100.0]] + grid[1:]
    assert sr.compare_frame(frame(grid=grid), frame(hash="B", grid=one_level))[0] == "NOISE"
    moved = [[110.0, 100.0, 100.0]] + grid[1:]
    assert sr.compare_frame(frame(grid=grid), frame(hash="B", grid=moved))[0] == "CHANGED"
    gone = [[10.0, 100.0, 100.0]] + grid[1:]
    assert sr.compare_frame(frame(grid=grid), frame(hash="B", grid=gone))[0] == "FAIL"
    # Koudelka: telemetry means only.
    assert sr.compare_frame(frame(), frame(hash="B", luma=50.2))[0] == "NOISE"
    assert sr.compare_frame(frame(), frame(hash="B", luma=52.0))[0] == "CHANGED"
    assert sr.compare_frame(frame(), frame(hash="B", rgb=[70.0, 50.0, 50.0]))[0] == "FAIL"


def test_compare_run() -> None:
    base = {"exit_code": 0, "frames": {"30": frame(), "120": frame()}, "audio_rms": 0.1, "fps": 60.0,
            "slow_frames": 2, "hwgs_fallback": 100, "settings": "x"}
    same = dict(base)
    assert sr.compare_run(base, same) == {"verdict": "PASS", "reasons": [], "warnings": []}
    crashed = dict(base, exit_code=-1073741819, frames={"30": frame()})
    r = sr.compare_run(base, crashed)
    assert r["verdict"] == "FAIL" and any("exit code" in x for x in r["reasons"]) and any("+120" in x for x in r["reasons"]), r
    silent = dict(base, audio_rms=0.0)
    assert sr.compare_run(base, silent)["verdict"] == "FAIL"
    slow = dict(base, fps=40.0, slow_frames=30, hwgs_fallback=5000, settings="y")
    r = sr.compare_run(base, slow)
    assert r["verdict"] == "PASS" and len(r["warnings"]) == 4, r
    bad_gpu = dict(base, validation_errors=3)
    assert sr.compare_run(base, bad_gpu)["verdict"] == "FAIL"


def test_parse_psx_log() -> None:
    # Same layout as host/psx_main.cpp's headless [telem] printf.
    line = ("[telem f={f:4d} t={t:6d}ms] pc=80012345 prims=1000 pgxp=900/1000 mdec=0 xa=12 rms=0.0150 spu=6 "
            "nb= 97.5% luma= 31.2 rgb=( 40.1, 30.2, 20.3) hash=00AB00CD00EF0011 1280x960 D3D11")
    text = "\n".join(line.format(f=f, t=t) for f, t in ((1, 10), (30, 100), (60, 200), (120, 400)))
    text += "\n[koudelka-headless] ran 99999 frames in 400.0 ms (249997.5 fps) (pc=0x0)\n"
    r = sr.parse_psx_log(text, [30, 120])
    assert sorted(r["frames"]) == ["120", "30"], r
    f = r["frames"]["120"]
    assert f["hash"] == "00AB00CD00EF0011" and (f["w"], f["h"]) == (1280, 960) and f["rgb"] == [40.1, 30.2, 20.3], f
    assert r["fps"] == 300.0 and r["finished"] and r["renderer"] == "D3D11", r
    assert abs(r["audio_rms"] - 0.015) < 1e-9


def test_parse_ps2_logs() -> None:
    text = ("[state] loaded frame 41234\n"
            "[nfg-hwgs] batches=10 (hw=9, fallback=1) | shapes=500 | hw_eligible=480 (96.00%: single=1, twopass_rgbonly=2, "
            "color_only=3) | fallback=20 | passes=4 draws=5 verts=6 loads=1 stores=1 displays=1\n"
            "wgpu: Validation Error: something\n")
    r = sr.parse_ps2_log(text)
    assert r["state_frame"] == 41234 and r["hwgs_eligible"] == 96.0 and r["hwgs_fallback"] == 20, r
    assert r["validation_errors"] == 1, r
    table = "frame wall_ms cpu_ms wait_window_ms wait_sound_ms shapes interpreted audio_ms\n"
    table += "".join(f"{100 + i} {30.0 if i == 0 else (40.0 if i == 5 else 16.7)} 5.0 0 0 10 0 20\n" for i in range(20))
    s = sr.parse_frame_log(table, 101)
    assert s["slow_frames"] == 1 and s["cpu_ms"] == 5.0 and s["p95_ms"] == 40.0, s
    assert sr.parse_frame_log("", 0)["fps"] is None


def test_wav_rms() -> None:
    with tempfile.TemporaryDirectory() as td:
        p = Path(td) / "s.wav"
        with wave.open(str(p), "wb") as wf:
            wf.setnchannels(2)
            wf.setsampwidth(2)
            wf.setframerate(48000)
            wf.writeframes(struct.pack("<4h", 16384, -16384, 16384, -16384))
        assert sr.wav_rms(p) == 0.5
        assert sr.wav_rms(Path(td) / "missing.wav") is None


def main() -> int:
    tests = [v for k, v in sorted(globals().items()) if k.startswith("test_") and callable(v)]
    for t in tests:
        t()
    print(f"state_regress_test: {len(tests)} tests passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())

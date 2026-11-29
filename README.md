<div align="center">

# 🌙 Shadow Hearts: Nocturne

## Feature Branch — Koudelka & PS1 Engine Tuning (`Koudelka-PS1`)

[![Branch](https://img.shields.io/badge/Branch-Koudelka--PS1-8E44AD?style=for-the-badge)](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/Koudelka-PS1)
[![Target](https://img.shields.io/badge/Target-nightly-9B1B30?style=for-the-badge)](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/nightly)
[![License: MIT](https://img.shields.io/badge/License-MIT-C8A45D?style=for-the-badge)](LICENSE)

*Dedicated engine-tuning and playtesting branch for the native **PS1 static-recompilation runtime** (`psxruntime` / `psxrecomp`) and **Koudelka** (PS1 NTSC-U, 4 discs: `SLUS_010.51`–`54`) before merging into [`nightly`](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/nightly).*

[**📖 Full Project README (`nightly`)**](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/nightly) · [**🏁 Stable Release (`main`)**](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/main) · [**🐛 Report Feedback**](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/issues)

</div>

---

> [!NOTE]
> **What This Branch Is For**
> `Koudelka-PS1` is a dedicated feature branch branched off [`nightly`](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/nightly). Its goal is to fine-tune the native PlayStation 1 static-recompilation engine and polish *Koudelka* end-to-end across all four discs—graphics, audio, FMVs, timing, input, and stability—then merge verified improvements cleanly back into `nightly`.
>
> For full installation instructions, tutorials, and Quadrilogy documentation, see the [`nightly`](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/nightly) or [`main`](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/main) README.

---

## Focus Areas (Targeting `nightly`)

### PS1 Engine & *Koudelka* Fine-Tuning Scope
- **R3000A Recompiler & GTE Accuracy** (`recomp/psxrecomp/`, `psxruntime/src/interpreter.cpp`, `gte.cpp`, `system.cpp`) — Tightening static recompilation, dynamic overlay handling, GTE fixed-point geometry precision, and exact 564,480 cycles/frame timing.
- **GPU Rendering & 1×–4× Upscaling** (`psxruntime/src/gpu.cpp`, `gpu_hw_d3d11.cpp`, `model_swap.cpp`) — Refining software and D3D11 hardware GPU rendering, pre-rendered background and 3D character compositing, blending/transparency edge cases, and optional 3D model-swap support.
- **MDEC FMVs & SPU1 / XA-ADPCM Audio** (`psxruntime/src/mdec.cpp`, `spu.cpp`) — Fine-tuning Q16 MDEC IDCT decoding, realistic `DMA1` MDECOUT timing, SPU1 44.1 kHz ADSR/IRQ9 fidelity, XA audio sync, and stutter-free audio pacing.
- **BIOS HLE, Hardware & 4-Disc Virtual CD-ROM** (`psxruntime/src/bios.cpp`, `cdrom.cpp`, `hw.cpp`, `state.cpp`) — Hardening `DICR`/DMA/timer/SIO0 behavior, seamless 4-disc progression (`SLUS_010.51`–`54`), memory card (`memcard.mcr`) reliability, and backward-compatible `PSXSTAT1`/`PSXSTAT2` save states.
- **Host Polish & Regression Telemetry** (`host/psx_main.cpp`, `scripts/koudelka_build.py`) — Tuning frame pacing, F1 Quick Menu responsiveness, controller/keyboard feel, and automated headless `--telemetry` verification.

### Compatibility Invariants
- Preserve full backward compatibility with existing *Koudelka* saves (`memcard.mcr`), save states (`PSXSTAT1`/`PSXSTAT2`), `keys.ini`, and `achievements.json`.

---

## How to Build & Test This Branch
1. Configure with the portable `llvm-mingw` Clang + Ninja toolchain (see `tools/portable/env.ps1`) and build `psxrecomp`, `psxruntime`, and `nocturne_psx` (using `ninja -j 1` for large host TUs on Windows).
2. Run headless `--telemetry` checks against your locally unpacked *Koudelka* installation to verify frame pacing, GPU/MDEC metrics, and SPU/XA audio stability.
3. Playtest live across exploration, tactical battles, FMVs, save-state load/save, and multi-disc transitions; include `--telemetry` output or reproduction steps when filing feedback.

---

> [!IMPORTANT]
> **Legal Notice (BYOD):** Like `main` and `nightly`, this branch contains **ZERO** copyrighted game assets, BIOS files, disc images, or saves. See the [`main` README](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/main) for full details.

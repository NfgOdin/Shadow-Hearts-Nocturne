<div align="center">

# 🌙 Shadow Hearts: Nocturne

## Feature Branch — PS2 Trilogy & Engine Tuning (`Trilogy-PS2`)

[![Branch](https://img.shields.io/badge/Branch-Trilogy--PS2-2E86C1?style=for-the-badge)](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/Trilogy-PS2)
[![Target](https://img.shields.io/badge/Target-nightly-9B1B30?style=for-the-badge)](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/nightly)
[![License: MIT](https://img.shields.io/badge/License-MIT-C8A45D?style=for-the-badge)](LICENSE)

*Dedicated engine-tuning and playtesting branch for the native **PS2 static-recompilation runtime** (`runtime` / `eerecomp` / `vurecomp`) and the **Shadow Hearts PS2 Trilogy** (**Shadow Hearts** `SLUS-20347`, **Shadow Hearts: Covenant** `SLUS-21041` / `SLUS-21044`, and **Shadow Hearts: From the New World** `SLUS-21326`) before merging into [`nightly`](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/nightly).*

[**📖 Full Project README (`nightly`)**](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/nightly) · [**🏁 Stable Release (`main`)**](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/main) · [**🐛 Report Feedback**](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/issues)

</div>

---

> [!NOTE]
> **What This Branch Is For**
> `Trilogy-PS2` is a dedicated feature branch branched off [`nightly`](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/nightly). Its goal is to fine-tune the native PlayStation 2 static-recompilation engine and polish all three PS2 *Shadow Hearts* titles (including *Covenant* Disc 1/2 and the optional Director's Cut add-on)—graphics, VU/EE performance, IOP/SPU2 audio, FMVs, timing, and stability—then merge verified improvements cleanly back into `nightly`.
>
> For full installation instructions, tutorials, and Quadrilogy documentation, see the [`nightly`](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/nightly) or [`main`](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/main) README.

---

## Focus Areas (Targeting `nightly`)

### PS2 Engine & Trilogy Fine-Tuning Scope
- **EE & VU0/VU1 Static Recompilers** (`recomp/eerecomp/`, `recomp/vurecomp/`, `runtime/src/ee/`, `runtime/src/vu/`) — Tightening MIPS R5900 and VU microprogram codegen, overlay/jump-table handling, VIF/DMAC throughput, and per-game hot paths across SH1, SH2, and SH3.
- **GS / wgpu Hardware & Tile Renderer** (`runtime/src/gs/gpu/`: `gpu.cpp`, `hwdraw.cpp`, `hwcache.cpp`, `tex_pack.cpp`, `tiles.cpp`, `*.wgsl`) — Refining texture cache invalidation, CLUT/VRAM hazards, alpha/blending and post-processing edge cases, resolution scaling, and GPU frame pacing.
- **IOP, SIF, CDVD & SPU2 Audio** (`runtime/src/iop/`, `runtime/src/spu2/`) — Hardening `SDRV_IOP` root-counter timing, `IOPUTY` SIF handler mirroring, async `sceCdSeek`, `SSHSys::DiskChange` automatic disc-swap for *Covenant* Disc 1/2, and clean SPU2/ADPCM audio pacing.
- **IPU & WMF FMV Playback** (`runtime/src/ipu/`, `host/fmv_player_win.cpp`) — Polishing cutscene decode/playback transitions, A/V sync, and frame-rate stability across all three PS2 games.
- **Host, Builders & Regression Suite** (`host/main.cpp`, `host/window.cpp`, `scripts/sh1_build.py`, `sh2_build.py`, `sh3_build.py`, `sh2_dc_upgrade.py`, `tests/`) — Improving frame pacing, F1 Quick Menu responsiveness, Judgement Ring input latency, and disc-free C++/Python regression coverage.

### Compatibility Invariants
- Preserve full backward compatibility with existing PS2 saves (`memcard.ps2`), save states (`.state`), `keys.ini`, and `achievements.json`.
- Maintain strict PS2 accuracy invariants (`SDRV_IOP` root-counter reset-on-compare, `IOPUTY` SIF handler mirroring, async `sceCdSeek`, and automatic `SSHSys::DiskChange` disc-swapping).

---

## How to Build & Test This Branch
1. Configure with the portable `llvm-mingw` Clang + Ninja toolchain (see `tools/portable/env.ps1`) and build `eerecomp`, `vurecomp`, `ps2runtime`, and `nocturne_ps2` (using `ninja -j 1` for large host TUs on Windows).
2. Run the disc-free C++ and Python regression suites (`ps2thbasetest`, `ps2sifcmdtest`, `ps2savetest`, `ps2vuregtest`, `ps2drawsetuptest`, `ps2tilelisttest`, `ps2pacetest`, plus `tests/*.py`).
3. Playtest live across *Shadow Hearts*, *Shadow Hearts: Covenant* (Disc 1/2), and *Shadow Hearts: From the New World*—covering Judgement Ring timing, battles, FMVs, disc swaps, and save/load flows.

---

> [!IMPORTANT]
> **Legal Notice (BYOD):** Like `main` and `nightly`, this branch contains **ZERO** copyrighted game assets, BIOS files, disc images, or saves. See the [`main` README](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/main) for full details.

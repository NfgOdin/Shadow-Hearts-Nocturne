# Shadow Hearts: Nocturne — Native Windows PC Port

A native Windows static-recompilation PC port of **Shadow Hearts: Covenant** (PS2 NTSC-U: Disc 1 `SLUS-21041` / Disc 2 `SLUS-21044`, CRC `F3BDB2E6`), built on a fork of `ps2-native-recomp` with **ISO-free unpacked game folders**, **Fast SSD Loading**, **DXC + multi-threaded shader startup**, and **seamless automatic Disc 1 ↔ Disc 2 switching**.

> **Legal / Bring-Your-Own-Disc:** This repository contains zero Sony BIOS files, game binaries, overlays, textures, audio, or disc images. You must supply your own legally dumped NTSC-U Disc 1 and Disc 2 images (`.iso`, `.chd`, `.cso`, or `.bin`/`.cue`).

---

## Quick Play (Already Built)

Double-click **`Shadow Hearts Nocturne.exe`** to open the modern Native Direct2D Trilogy Launcher (with animated Judgment Ring hero, live `keys.ini` settings, Trophy Gallery, Save States & Screenshots browser, and Tools), or run **`Shadow Hearts Nocturne Setup.cmd`** (`[7]` to play Covenant directly, `[5]` for the Trilogy Launcher).

### Controls & Shortcuts
- **Quick Menu Hub:** `F1` (or hold `Select` + press `Start` / `Guide` on a controller)
  - Compact Main Hub: `Resume`, `Quick save (Slot N)`, `Quick load (Slot N)`, `Save States (0-9) >`, `Take screenshot`, `Achievements (XX / 110)`, `Settings >`, and `Quit the game`.
  - **Save States Manager (`F1 → Save States`) & 0–9 Slots:**
    - 10 independent slots (`Slot 0`–`Slot 9`) stored as compact LZ4-compressed 1×-VRAM saves (`~10 MB` at any resolution scale — **~10× smaller** than 104 MB 4× uncompressed states, while preserving backward compatibility with legacy `.state` files).
    - **Instant Hotkeys:** `Ctrl + Numpad 0–9` saves directly to Slot `0–9`, and `Shift + Numpad 0–9` loads Slot `0–9`.
    - **Slot Manager & Optional Picker:** Browse all 10 slots with live `160×112` thumbnail previews, timestamps, area/map, party level, playtime, disc #, and Save (`S`/`X`), Load (`Enter`/`L`), or Delete (`Del`/`Y`). Toggle `F5/F8 opens slot picker` in `Settings > Controls` to pop open the Slot 0–9 Picker directly on `F5`/`F8`.
  - **Settings > Graphics Tab** (`Q`/`E` or `L1`/`R1` or click tabs):
    - **Resolution (2^n):** Cycles powers of 2 (`1x`, `2x`, `4x`, `8x`, ..., up to GPU-safe maximum based on `maxStorageBufferBindingSize`) with live pixel resolution and estimated VRAM (`MB`/`GB`).
    - **Custom scale (`1`–`gpu_max_scale`):** Press Enter to type any whole integer scale from `1` up to your GPU's safe limit with live resolution & VRAM preview.
    - **Single-Pass GPU Tile Binning (`on` by default at 2×+) + Auto `16×16` Tiles at 4×+:** Offloads primitive-to-tile filtering into on-chip GPU shared memory (`raster_gpu`), cutting 4× CPU render overhead by **2.5×** (`590 ms/s → 236 ms/s`) while targeting bit-exact PS2 accuracy and **~3× faster 8× scaling**.
    - **FPS Limit & High-FPS Speed Sync:** `30`, `60`, `120`, `144`, `240`, `Match Display (<Hz> Hz)`, or `Unlimited`, paired with `High-FPS speed sync` (ON by default) to keep IOP/SPU2 audio at exact 48 kHz real-time and auto-hold 60 Hz during FMVs.
    - **Depth-Aware Lighting & Post-Processing (Live in `blit.wgsl`):** Resolves the active PS2 GS Z-buffer on the GPU (zero CPU readback) to power live **SSAO (`0–100%`)**, **Bloom / HDR Glow (`0–100%`)**, **SSGI Light Bounce (`0–100%`)**, **Filmic Tone Map (`on`/`off`)**, and **Gothic Vignette (`0–100%`)** — all off by default for authentic PS2 visuals.
    - **Live Image & Display Controls:** VSync / Present Mode (`Mailbox` / `Fifo` / `Immediate`), Picture look (`F2`), Text and menus (`soft` / `sharp` / `sharpest`), Aspect Ratio (`4:3 Classic` / `16:9 Widescreen` / `Stretch to Fill`), Brightness (`-50..+50%`), Contrast (`50..150%`), Saturation (`0..200%`), Gamma (`0.50..2.00`), CRT Scanlines (`0..100%`), Deinterlacing (`on` / `off`), Achievement Toast Gradient Theme (4 selectable Shadow Hearts palettes, default **Dynamic Tier-Tinted**), Graphics chip, Graphics API (`Direct3D 12` / `Vulkan`), Async GPU submit (`on` / `off`), GPU tile binning (`on` / `off`), Full Screen (`F11`), and Reset Image Defaults.
  - **Settings > Audio Tab:** Master Volume (`0–100%`), Mute (`on` / `off`), Output Device switcher, Audio Time-Stretch (`on` / `off`), Achievement & UI Chime Volume (`0–100%`), Music & Voices (`SPU2 Core 0`), and Sound Effects (`SPU2 Core 1`).
  - **Settings > Controls Tab:** `Fast disc loading (SSD)` (`on` by default, live toggle for ~16× faster SSD loading vs authentic PS2 DVD timing), `F5/F8 opens slot picker` toggle, Show key card, and live in-menu key rebinding (`Change keys >`).
- **Clean Game-Only Screenshot:** `F12` or `F1` → `Take screenshot`
  - Captures **only the game picture** (never the `F1` menu) as a lossless PNG in `%USERPROFILE%\Pictures\Game Screenshots\ShadowHeartsCovenant_YYYY-MM-DD_HH-MM-SS.png`.
- **Shadow Hearts: Covenant Trophy Gallery & Achievements (`F1` → `Achievements`):**
  - **110 custom achievements** stairstepped across 7 tiers: **Mark (24)**, **Sigil (19)**, **Crest (15)**, **Sovereign (11 — hardcore endgame ceiling)**, **The Covenant Capstone (1)**, **Follies (15)**, and **Curiosities (25 — hidden story milestones, optional dungeons, and tagged `(Missable)` moments)**, tracked live from NTSC-U `SSH_SAVE` EE RAM and persisted in `games\sh2-covenant\achievements.json`.
  - **Native High-Res Trophy Gallery GUI:** Crisp anti-aliased Windows TrueType typography, interactive 8-tab Tier Strip with live per-tier completion counts, scrollable beveled gradient Achievement Cards with ornate multi-tone tier medallions and inline progress bars, and a right-side Showcase Inspector displaying full descriptions, progress meters, Tier Mastery breakdowns, and auto-captured Achievement Screenshot previews.
  - **High-Res Unlock Toast & Smart Burst Coalescing:** Individual unlocks (1–3 on the same frame) trigger a harmonic chime, a matching TrueType + ornate medallion top-right toast, and a composited PNG screenshot in `%USERPROFILE%\Pictures\Game Screenshots\Achievement_<Name>_<YYYY-MM-DD>.png`. Bulk retroactive unlocks (4+ on the same frame when loading an existing save) coalesce into 1 summary toast and 1 screenshot.
  - Browse with mouse hover/click/wheel, `Up`/`Down`, `PageUp`/`PageDown` fast jump, `Q`/`E` (or `L1`/`R1` or click tabs) to filter by Tier, `Left`/`Right` (or click pills) to filter `All / Unlocked / Locked`, and `Tab` (or `Y` or click) to reveal/hide Secret & `(Missable)` Curiosities.
- **Visual Presets / Filters:** `F2`
- **Quick Save / Quick Load:** `F5` / `F8` (save states also remember which disc is active)
- **Custom Keys & Settings:** Edit `games\sh2-covenant\keys.ini`
- **Memory Card Saves:** Saved automatically to `games\sh2-covenant\memcard.ps2`
- **Title Bar Stats:** Displays FPS, Task Manager-normalized total CPU % + main emulation thread single-core % (`CPU X% (main Y%)`), GPU %, RAM, and audio queue ms.

### ISO-Free Unpacked Folders & Seamless 2-Disc Support
Both discs are unpacked into standard file folders (`games\sh2-covenant\disc1_files\` and `games\sh2-covenant\disc2_files\`) with identical cross-disc files deduplicated via NTFS hardlinks and verified bit-for-bit against your original disc images. Once verified, the builder never needs `.iso` files again (and optionally offers to delete your original source images to reclaim disk space).

Because NTSC-U `SLUS_210.41`/`SLUS_210.44` and all three code overlays (`OPENING.BIN`, `FIELD.BIN`, `BATTLE.BIN`) are byte-identical between Disc 1 and Disc 2, when the game invokes `SSHSys::DiskChange` (at the end of Disc 1 or when loading a Disc 2 save from Disc 1), the runtime detects the target disc index before the ISO9660 Primary Volume Descriptor (sector 16) read completes and seamlessly mounts `disc2_files` (or `disc1_files`), allowing the game to reload `PKFINFO.TBL` and `LSD.PKB` automatically without manual disc swapping.

---

## Key Engine & Runtime Fixes for Shadow Hearts: Covenant

1. **IOP Hardware Timer Reset-on-Compare (`runtime/src/iop/libs.cpp`):**
   - `SDRV_IOP.IRX` schedules a 1 kHz root-counter callback via `timrman::SetTimerHandler` and calls `GetTimerCounter` before returning to guard against overruns.
   - Hardware root counters reset to `0` on compare match; previously `g_hard_timer_start` was never reset on tick, causing `SDRV_IOP` to see an ever-growing counter and exponentially double its audio timer interval (`1ms → 2ms → 4ms → ... → 17s`), stalling audio and deadlocking the opening credits movie at ~29.6 seconds.
2. **SIF Command Handler Mirroring (`runtime/src/iop/sif.cpp`):**
   - Mirrored `sceSifSetCmdBuffer` / `sceSifAddCmdHandler` / `sceSifRemoveCmdHandler` entries into IOP guest RAM so Nautilus's `IOPUTY.IRX` registers its command handler cleanly without hanging during boot.
3. **Async `sceCdSeek` Completion (`runtime/src/iop/cdvd.cpp`):**
   - Fired `SCECdFuncSeek` (`finish_cd(4)`) asynchronously so Nautilus's `FIO.IRX` completes disc seeks cleanly.
4. **Full Ahead-of-Time `MWo3` Overlay Translation (`recomp/main.cpp`, `recomp/eerecomp_gen.cpp`, `scripts/sh2_prepare_overlays.py`):**
   - Raised the code-window capture cap to 3 MiB (`0x300000`) and deduplicated overlapping `PT_LOAD` overlay segments.
   - Added `MWo3` `.text` bounds detection and whole-image + leaf + ELF-pointer scanning in `eerecomp` so detected `.text` functions in `OPENING.BIN`, `FIELD.BIN`, and `BATTLE.BIN` (including internal vtables, switch jump tables, and static constructors) are compiled ahead-of-time at `-O2` with check words strictly on immutable `.text` instructions (greatly reducing mid-game `ee-live` translation stalls).
5. **Audio & Background Live-Compiler Smoothness (`host/stretch.hpp`, `host/stretch.cpp`, `host/window.cpp`, `runtime/src/ee_live.cpp`, `runtime/src/vu_live.cpp`):**
   - Added clean audio pause/fade during the `F1` quick menu (so menu pauses never drain the audio queue or trigger underruns), tuned the audio safety buffer (`target_ms = 85 ms`), and throttled fallback live-compile threads on 4-core CPUs so background compilation never starves gameplay or audio.
6. **ISO-Free Virtual Disc Folders, Fast SSD Loading & Multi-Disc Auto-Swap (`runtime/src/disc.cpp`, `runtime/src/disc_folder.cpp`, `runtime/src/iop/cdvd.cpp`, `runtime/src/iop/cdvdfsv.cpp`, `host/main.cpp`):**
   - Hardened `disc_folder.cpp` with 32-slot LRU file caching, Unicode-safe paths, tab-delimited manifest parsing (safe for filenames with spaces), path-traversal guards, and short-read diagnostics.
   - Added ~16× faster SSD disc timing (`Fast disc loading (SSD)`, ON by default, live toggle in `F1 → Settings → Controls` and `fast_disc = on/off` in `keys.ini`).
   - Added direct double-click auto-detection in `Shadow Hearts Nocturne.exe` for `games\sh2-covenant\disc1_files` + `disc2_files` (with fallback to legacy `disc.iso`/`disc2.iso`) and `SSHSys::DiskChange` automatic disc switching.
7. **4x Resolution 60 FPS Battle Performance, Fast DXC Shader Startup & GPU Controls (`runtime/src/gs/gpu/gpu.cpp`, `runtime/src/gs/gpu/gs.wgsl`, `runtime/src/dmac.cpp`, `host/window.cpp`, `host/quickmenu.cpp`, `host/keymap.cpp`):**
   - Fixed a circular upload cache overlap bug in `cache_insert()` that previously shattered battle frames into 79 WebGPU submits per frame (now 1 submit/frame) and expanded the upload cache to 64 MB with inter-frame headroom rotation.
   - Fixed a full-screen 1:1 sprite copy precision check in `gs.wgsl` that triggered a 49-tap (196 atomic load) tent filter at 4x scale (`10.93 ms` -> `<1 ms` for that pass), cutting total 4x battle GPU frame time from `20.23 ms` to `7.64 ms` (`2.65x` faster).
   - Auto-fetches Microsoft DXC (`dxcompiler.dll` + `dxil.dll`) on Windows and parallelizes startup compute pipeline compilation across CPU threads to dramatically cut startup shader compile times.
   - Enabled the async GPU submit thread by default on Windows (`PS2_GPU_SUBMIT_THREAD=1`), batched `VIF1`/`GIF` DMA chain ring posts, added GPU adapter / Graphics API / live Async Submit Thread controls to the `F1` Quick Menu & `keys.ini`, and normalized the title bar CPU % readout to match Windows Task Manager alongside main-thread % (`CPU X% (main Y%)`).

---

## Building from Your Own Disc Images (Windows)

Double-click [`Shadow Hearts Nocturne Setup.cmd`](Shadow%20Hearts%20Nocturne%20Setup.cmd) and select **`[2]` Build / Update Shadow Hearts: Covenant (1915)**:
- Automatically downloads the portable build toolchain (`llvm-mingw`, CMake, Ninja, Python), SDL2, `wgpu-native`, and Microsoft DXC on a fresh clone.
- Unpacks your NTSC-U Disc 1 & Disc 2 images (`.iso`, `.chd`, `.cso`, or `.bin`/`.cue`) directly into `games\sh2-covenant\disc1_files\` and `disc2_files\`, deduplicates shared files via NTFS hardlinks, verifies bit-for-bit against your source images, and optionally offers to delete your original source images.
- Automatically upgrades and cleans up legacy `games\sh2-covenant\disc.iso` / `disc2.iso` copies if present.
- Preserves your saves (`memcard.ps2`) and keybindings (`keys.ini`).
- Translates the game executable, all 3 overlays (`OPENING.BIN`, `FIELD.BIN`, `BATTLE.BIN`), and any recorded VU1/VU0 vector programs, then stages **`Shadow Hearts Nocturne.exe`** (Émigré Collection Launcher), **`engine\nocturne_ps2.exe`** (Shared PS2 Engine), and **`games\sh2-covenant\game.dll`** (Game Module).

Once built, double-click **`Shadow Hearts Nocturne.exe`** for the Launcher, or use [`Shadow Hearts Nocturne Setup.cmd`](Shadow%20Hearts%20Nocturne%20Setup.cmd) (`[5]`–`[8]`, `[P]`) to launch any game directly!

<div align="center">

# 🌙 Shadow Hearts: Nocturne

## Nightly Edition (`nightly`)

**Native Windows PC Port of the *Émigré Collection* (*Koudelka* & *Shadow Hearts* 1–3, PS1 + PS2) — Bleeding-Edge Pre-Release**

[![Branch: Nightly](https://img.shields.io/badge/Branch-nightly-9B1B30?style=for-the-badge)](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/nightly)
[![Windows CI](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/actions/workflows/ci.yml/badge.svg)](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/actions/workflows/ci.yml)
[![Platform](https://img.shields.io/badge/Platform-Windows%2010%2F11%20x64-0078D6?style=for-the-badge&logo=windows)](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/releases/download/v1.0.0/Nocturne-main-v1.0.0-Win.zip)
[![Release](https://img.shields.io/github/v/release/NfgOdin/Shadow-Hearts-Nocturne?style=for-the-badge&color=9B1B30&label=Latest%20Release)](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/releases/download/v1.0.0/Nocturne-main-v1.0.0-Win.zip)
[![License: MIT](https://img.shields.io/badge/License-MIT-C8A45D?style=for-the-badge)](LICENSE)
[![Games](https://img.shields.io/badge/%C3%89migr%C3%A9%20Collection-Koudelka%20%7C%20SH1%20%7C%20SH2%20%7C%20SH3-2B1B3D?style=for-the-badge)](#supported-collection-titles)
[![Reddit: r/ShadowHeartsNocturne](https://img.shields.io/badge/Reddit-r%2FShadowHeartsNocturne-FF4500?style=for-the-badge&logo=reddit&logoColor=white)](https://www.reddit.com/r/ShadowHeartsNocturne/)

<br>

[![Download Latest Release (Nocturne-main-v1.0.0-Win.zip)](https://img.shields.io/badge/%E2%AC%87%20DOWNLOAD%20LATEST%20RELEASE-Nocturne--main--v1.0.0--Win.zip-9B1B30?style=for-the-badge&logo=windows&logoColor=white)](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/releases/download/v1.0.0/Nocturne-main-v1.0.0-Win.zip)

<sub><b>1-Click Portable Download (Quiver-Compatible):</b> Unzip anywhere and double-click <code>Shadow Hearts Nocturne.exe</code> — the built-in <b>3-Step Setup Walkthrough</b> opens automatically on first run (you do <b>not</b> need to download the background <code>engine-*</code> auto-updater releases).</sub>

<br>

*Unified inside a single 1890s Gothic Direct2D Soul Chronicle Hub (`Shadow Hearts Nocturne.exe`), powered by native C++20 static recompilation (`psxrecomp` + customized `ps2-native-recomp`) with a Shared Engine + Per-Game `game.dll` architecture for fast Quick Updates, a clean-room *Covenant* Director's Cut Upgrader, *Koudelka* high-poly `.glb` 3D Model Swaps, Online & LAN Co-op (Beta), a 4-Layer Lua/C++ Mod Engine, an interactive Grimoire Archives Library, and the opt-in Soul Tarot Card Game (Beta).*

[**✨ What's New**](#whats-new-in-nightly-vs-main) · [**🏁 Stable Release (`main`)**](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/main) · [**⬇ Direct Download (`Nocturne-main-v1.0.0-Win.zip`)**](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/releases/download/v1.0.0/Nocturne-main-v1.0.0-Win.zip) · [**🚀 Quick Start**](#quick-start-5-minutes-to-play) · [**🏆 Credits & How to Join**](#-credits-notable-mentions--how-to-get-featured) · [**💬 Reddit (`r/ShadowHeartsNocturne`)**](https://www.reddit.com/r/ShadowHeartsNocturne/) · [**🛠 FAQ**](#troubleshooting--faq)

</div>

---

> [!NOTE]
> **What the `nightly` Branch Is For**
> `nightly` is the **active pre-release integration branch** for Shadow Hearts: Nocturne. New features, netcode tuning, bug fixes, and localization updates land here first for community playtesting before being promoted to the [**Stable Release (`main`)**](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/main) branch.
>
> You can opt into Nightly updates anytime via **Launcher → Tools → Updates → Channel: Nightly → Quick Update**. Active experimental work-in-progress branches targeting `nightly` include [`retro-achievements`](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/retro-achievements) and [`coop-tuning`](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/coop-tuning).

---

## ✨ What's New in Nightly (vs. `main`)

Compared to the current [`main`](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/main) release, **Nightly Edition** adds:

- **1-Click Launcher Bug Reporter & Official Reddit Community (`r/ShadowHeartsNocturne`)** — Click the top-bar **Bug** icon in `Shadow Hearts Nocturne.exe` to collect hardware, disc serials, settings, and privacy-scrubbed logs (`<USER>` redacted; zero ROMs or saves) into a portable `bug_reports/*.md` file and pre-filled GitHub Issue, or click **Reddit** to join [r/ShadowHeartsNocturne](https://www.reddit.com/r/ShadowHeartsNocturne/).
- **Native `.DDS` HD Texture Support & Built-In PCSX2 Pack Converter *(Beta)*** — Zero-dependency C++20 `.DDS` decoder (RGBA8/BGRA8/RGB24/L8/LA8 + BC1/DXT1, BC2/DXT3, BC3/DXT5, BC4, BC5, and full 8-mode BC7) plus native multi-threaded `engine/nocturne_texconv.exe` & Launcher **Import / Convert PCSX2 Pack (.dds / .png)** workflow (#25).
- **Drop-In PS2 `.pnach` & PS1 GameShark `.txt` Cheat Engine *(Beta)*** — Drop `.pnach` (PS2) or GameShark `.txt`/`.cht` (PS1 *Koudelka*) cheat files into `games\<slug>\cheats\`, toggle named `[Sections]` in the Launcher, and play safely with automatic Achievement pause & Co-op disable (#26).
- **8-Tab Nocturne Mod Studio (`Launch Mod Studio.cmd` / `mod-studio` branch)** — Expanded with **Cheats Studio (`.pnach` / PS1 `.txt`)** and **PCSX2 `.DDS` Converter** tabs plus modular helpers under `tools/mod_studio/`.
- **Shadow Hearts 1 Ultrawide, Deinterlacing & Covenant DC Upgrader Fixes** — Fixed SH1 2D field-room aspect/character alignment & battle UI scaling at 21:9/32:9 (#22), fixed inverted `g_odd_field` deinterlace jitter & blurry 1× field blend (#20), and added dynamic `FIELD.BIN` Tailor patching + PAL guard + idempotency in `sh2_dc_upgrade.py` (#23).
- **Experimental / Beta Safe-Mode Gate (`OFF` by default)** — Opt-in **Experimental / Beta Features** toggle in Launcher & `F1` Settings keeps un-greenlit graphics (PGXP, Native scRGB HDR, Real-Time FMV Enhancer, heavy Post-FX), HD Packs, Cheats, Turbo/Ring Auto-Pause, Co-op, and Gameplay Mods safely hidden and forced `OFF` until opted into.
- **PAL Region Support & Optional `xdelta3` Patcher** — Recognizes PAL serials across the Émigré Collection with automatic 50 Hz PAL timing (`--ntsc` override), dynamic `MWo3`/`.CPX` overlay support for SH2/SH3, and optional `--patch` / `--patch1` / `--patch2` `xdelta3` fan-translation patching during build.
- **1-Click PCSX2 / DuckStation Save Importer & Pre-DC Auto-Backup** — Import standard 8 MB PCSX2 `.ps2` or 128 KB DuckStation/PS1 `.mcr`/`.mcd`/`.srm` memory cards straight from **Launcher → Saves** with header/size validation and automatic timestamped backup of your existing memory card, plus automatic `memcard.ps2` snapshotting before every Director's Cut upgrade (`sh2_dc_upgrade.py`).
- **100% 10-Language UI Localization (`EN` / `ES` / `IT` / `FR` / `DE` / `PT-BR` / `JA` / `RU` / `KO` / `ZH-CN`)** — Shared UTF-8 localization engine across the Soul Chronicle Hub, Launcher pages, F1 Settings, tooltips, and PS1/PS2 achievement unlock toasts, with crisp vector flags in the Launcher switcher (community PRs welcome to polish `ru`, `ko`, and `zh-CN`!).
- **Chord Hotkeys, Safer Quick-Saves & Custom Cover Art** — Customizable hotkey chords (including gamepad `L3` toggle / `R3` hold Turbo Fast-Forward), safer `Ctrl+Numpad 0–9` quick-save & `Shift+Numpad 0–9` quick-load states, and custom per-game cover art on the Launcher Home screen.
- **Co-op Netcode & Desync Recovery Overhaul (Beta)** — Frame-matched `SyncHash` ring buffer for automatic `<1s` desync self-heal, 8-frame UDP input redundancy, semantic *Koudelka* `SyncHash` (eliminating false resyncs), Host-only memory card mirroring, locked 60 Hz spectator / capped 2× catch-up pacing, and cleaner battle-turn handoffs.
- **Standalone *Koudelka* Durability Mod & Mod Engine Fixes** — New standalone Nocturne Durability Mod displaying the currently highlighted weapon's durability in Equip/Battle menus, plus heap-relocated controller scanning.
- **Émigré Collection Polish & Stability Fixes** — Unified **Émigré Collection** branding across the Launcher & all 10 language packs, SH3-as-SH1 matcher fix, *Koudelka* `Start+Select` soft-reset & PGXP 2D bleed fixes, `sh2_build.py` `INSTALL_DIR` fix (#10), and clean headless/no-audio shutdown.

---

⭐ **If this project helps you, please star the repo — it helps more people find it.**

> *"Companies move on and let classics fade into shelves and old hardware. This was built by fans who refused to let them disappear—one late night and one stubborn bug at a time. If it brought back even one memory you thought was gone, a dollar goes a long way toward keeping the lights on and the servers running."*
>
> — **NfgOdin**

[![Donate via PayPal](https://img.shields.io/badge/Donate_via_PayPal-00457C?style=for-the-badge&logo=paypal&logoColor=white)](https://www.paypal.com/donate/?hosted_button_id=JDKMLHCTTYAGE)

<sub>Donations are voluntary gifts that support development time and Co-op relay server hosting. They are not a purchase: they buy no game content, access, builds, or perks. Everything in this repository is and will remain free and open-source.</sub>

---

> [!IMPORTANT]
> **Legal Notice — Bring Your Own Discs (BYOD):**
> This repository and its releases contain **ZERO** copyrighted game code, Sony BIOS files, disc images, extracted binaries, overlays, textures, audio, or saves. You must supply your own legally dumped retail disc images (`.iso`, `.chd`, `.cso`, or `.bin`/`.cue`). Each game's code is statically recompiled **locally on your own PC** into `games\<slug>\game.dll`.

---

> [!NOTE]
> **Artwork Policy — 100% Procedural Vector Defaults & Call for Community Artists:**
> The Launcher ships with **zero bundled AI artwork and zero copyrighted retail art** — game tiles default to clean, procedural Direct2D **Gothic Crest** emblems (players can drop in their own custom covers anytime via **Change Cover Art** on the Home Hub or `games\<slug>\cover.png`), language flags are procedural vectors, and the opt-in **Soul Tarot *(Beta)*** card game renders procedural gothic tarot faces by default (with custom card-art pack support).
>
> **Artists welcome!** If you're a human artist who wants to contribute original cover art, Soul Tarot card illustrations, or icons for the Launcher, please open a [GitHub Issue](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/issues) or Pull Request—we are more than happy to include your work with full credit in the Launcher and README.

---

> [!WARNING]
> **Active Beta Software — Nothing Is 100% Tested or Bug-Free!**
> **Shadow Hearts: Nocturne** is an **ongoing, community-tested Beta project**. Nothing in this collection is considered "100% stable" or completely bug-free—every game, graphics option, mod layer, upgrader, and Co-op feature still needs real-world playtesting across different PCs and full playthroughs.
>
> **We genuinely need testers!** If you run into crashes, visual glitches, audio quirks, Co-op desyncs, or broken UI, please report them on [GitHub Issues](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/issues) (include your commit hash from **Launcher → Tools → Updates**, your GPU/OS, and logs from `games\<slug>\logs\` or `F9` in PS2 / `F10` in Co-op). Use **Launcher → Tools → Updates → Quick Update** to grab fixes quickly!

---

## Quick Navigation (Table of Contents)

- [✨ What's New in Nightly (vs. `main`)](#whats-new-in-nightly-vs-main)
- [Supported Collection Titles](#supported-collection-titles)
- [How It Works (Shared Engine + `game.dll` Fast Updates)](#how-it-works-shared-engine--gamedll-fast-updates)
- [Highlights & Feature Showcase](#highlights--feature-showcase)
  - [🏰 4-Panel Gothic Command Hub, Localization, Grimoire Archives & Card Album](#-4-panel-gothic-command-hub-localization-grimoire-archives--card-album)
  - [🕯 Koudelka (PS1) Native Engine, Visual Remaster & `.glb` 3D Model Swaps](#-koudelka-ps1-native-engine-visual-remaster--glb-3d-model-swaps)
  - [🎨 Shadow Hearts I / II / III (PS2) Native Engine, True Hor+ & Wave G Post-FX](#-shadow-hearts-i--ii--iii-ps2-native-engine-true-hor--wave-g-post-fx)
  - [⚔ Shadow Hearts: Covenant — Clean-Room Director's Cut Upgrader (Beta)](#-shadow-hearts-covenant--clean-room-directors-cut-upgrader-beta)
  - [👥 Online & LAN Turn-Authority Co-op Multiplayer *(Beta)*](#-online--lan-turn-authority-co-op-multiplayer-beta)
  - [🧩 4-Layer Gameplay Mod Engine, Bundled Mods & Mod SDK](#-4-layer-gameplay-mod-engine-bundled-mods--mod-sdk)
  - [🎯 Judgment Ring Dojo, `F1` Quick Menu, Save States & 310 Trophies](#-judgment-ring-dojo-f1-quick-menu-save-states--310-trophies)
- [System Requirements](#system-requirements)
- [Quick Start (5 Minutes to Play)](#quick-start-5-minutes-to-play)
- [Complete Step-by-Step Tutorials](#complete-step-by-step-tutorials)
  - [1. Fresh Install Walkthrough (No Git or Visual Studio Required)](#tutorial-install)
  - [2. Preparing & Verifying Your Disc Images](#tutorial-discs)
  - [3. Updating (Quick Updates & Stable vs. Nightly)](#tutorial-updating)
  - [4. Direct Launch & Steam Shortcuts (`--play`)](#tutorial-direct-launch)
  - [5. Shadow Hearts: Covenant — Director's Cut Permanent Upgrader (Regular & UnDub)](#tutorial-directors-cut)
  - [6. Koudelka — High-Poly `.glb` 3D Skinned Model Swaps](#tutorial-model-swap)
  - [7. HD Texture Packs, Offline `.PKB` Extraction & AI 4× Upscaling](#tutorial-hd-textures)
  - [8. HD FMV Packs & AI Video Upscaling](#tutorial-hd-fmvs)
  - [9. Gameplay Mods, Bundled Catalog & Nocturne Mod Studio & SDK](#tutorial-mods)
  - [10. Online & LAN Turn-Authority Co-op Multiplayer *(Beta)*](#tutorial-coop)
  - [11. Save Management, Memory Cards, Save States & Backups](#tutorial-saves)
  - [12. Baking Captured VU1/VU0 Vector Microprograms](#tutorial-vu1)
  - [13. Controls, Gamepad Setup & Full Keyboard Shortcuts](#tutorial-controls)
- [Troubleshooting & FAQ](#troubleshooting--faq)
- [Folder Layout Reference](#folder-layout-reference)
- [Building & Testing From Source (Developers)](#building--testing-from-source-developers)
- [Credits & License](#credits--license)

---

## Supported Collection Titles

> All 4 games run at **locked native 60 FPS** (PS2 PAL discs auto-detect **50 Hz**, overridable via `--ntsc`) for accurate timing, audio, and cutscenes, with on-demand **Turbo Fast-Forward** (`Tab` hold / `F3` toggle / gamepad `L3` toggle & `R3` hold). Expect Beta quirks and please report issues you discover!

| # | Chronicle | Platform & Supported Serial(s) | Discs | Local Game Module | Key Features & Enhancements *(Active Beta)* |
|---|---|---|---|---|---|
| **0** | **Koudelka** *(1898)* | PS1 NTSC-U `SLUS-01051` / `01100` / `01101` / `01102` *(PAL `SLES-02897`–`32901` recognized by unpacker; PAL overlays WIP)* | 4 | `games\koudelka\game.dll` | Native R3000A + GTE static recomp, D3D11 Hardware GPU (`1×`–`8×`) & CPU Software (`1×`–`4×`), PGXP Subpixel + Persp UV, 5 Visual Presets (FXAA, Gothic Bloom, Vignette, AMD CAS, AMD FSR 1.0, 1898 Candlelight, 24-bit De-Dither), **Layer 1d `.glb` 3D Skinned Model Swaps**, SPU1 Hardware Reverb + 4-tap ADPCM, **50-Trophy Gallery**, Collectible Card drops & `[Square]` NPC Duels, `PSXSTAT3` save states, 4-disc auto-swap, **Online/LAN Co-op (up to 3P, Beta)** |
| **I** | **Shadow Hearts** *(1913)* | PS2 NTSC-U `SLUS-20347` · PAL `SLES-50677` / `50822` *(+ `--patch` xdelta3)* | 1 | `games\sh1\game.dll` | Native AOT static recomp, Auto-PAL 50 Hz (`--ntsc`), True Hor+ Widescreen (`16:10` / `16:9` / `21:9` / `32:9` / `Auto`) with 1:1 2D field alignment protection, low-latency Judgment Ring pipeline, **75-Trophy Gallery**, Area Autosave + LZ4 Save States, Offline `.PKB` Texture (`~1,000+` PNGs) & FMV (`19` cutscenes) Extractor, 1-Click VU1 Baker, Co-op *(up to 4P, Beta — untested)* |
| **II** | **Shadow Hearts: Covenant** *(1915)* | PS2 NTSC-U `SLUS-21041` (D1) / `SLUS-21044` (D2) · PAL `SLES-82030`/`82031` *(+ optional JP DC `SLPS-73214`, `--patch1`/`--patch2` xdelta3)* | 2 | `games\sh2-covenant\game.dll` | Native AOT static recomp (dynamic `MWo3` overlays), Auto-PAL 50 Hz, Disc 1 ↔ Disc 2 auto-swap with NTFS hardlink deduplication, **Clean-Room Director's Cut Permanent Upgrader (Regular & UnDub + English `.MSC` translation engine)**, True Hor+ Widescreen + HUD Pillar-Anchor, Live Ring HUD & Strict Ring Mode, **110-Trophy Gallery**, Area Autosave + LZ4 Save States, Offline `.PKB` Extractor (~5,650 PNGs + 40 FMVs), Co-op *(up to 4P, Beta — untested)* |
| **III** | **Shadow Hearts: From the New World** *(1929)* | PS2 NTSC-U `SLUS-21326` · PAL `SLES-54711` *(+ `--patch` xdelta3)* | 1 | `games\sh3-ftnw\game.dll` | Native AOT static recomp (dynamic `.CPX` overlays), Auto-PAL 50 Hz, True Hor+ Widescreen + HUD Pillar-Anchor, Live Ring HUD & Strict Ring Mode, **75-Trophy Gallery**, Area Autosave + LZ4 Save States, Offline `.PKB` Texture & FMV Extractor, `1×`–`12×` Launcher / custom internal scale + Depth Post-FX, Co-op *(up to 4P, Beta — untested)* |

---

## How It Works (Shared Engine + `game.dll` Fast Updates)

**Shadow Hearts: Nocturne** separates the open-source shared engine binaries from your locally compiled game modules:

```mermaid
flowchart LR
    L["Shadow Hearts Nocturne.exe<br/>(1890s Gothic Direct2D Hub)"]
    PS1["engine/nocturne_psx.exe<br/>(Shared PS1 Runtime + D3D11 + Co-op)"]
    PS2["engine/nocturne_ps2.exe<br/>(Shared PS2 Runtime + wgpu + Co-op)"]
    K["games/koudelka/game.dll<br/>(Built once from your PS1 discs)"]
    S1["games/sh1/game.dll<br/>(Built once from your SH1 disc)"]
    S2["games/sh2-covenant/game.dll<br/>(Built once from your SH2 discs)"]
    S3["games/sh3-ftnw/game.dll<br/>(Built once from your SH3 disc)"]

    L --> PS1
    L --> PS2
    PS1 --> K
    PS2 --> S1
    PS2 --> S2
    PS2 --> S3
```

- **Compile each game once:** Your discs are unpacked into fast SSD folders and statically recompiled into `games\<slug>\game.dll` on your own machine.
- **Fast Quick Updates:** Clicking **Quick Update** in the Launcher downloads SHA-256-verified shared engine binaries (`Shadow Hearts Nocturne.exe`, `engine\nocturne_ps2.exe`, `engine\nocturne_psx.exe`), upgrades official bundled mods (preserving your `settings.json`), and restarts—typically in a few seconds without recompiling your games.
- **Automatic ABI safety:** Every `game.dll` exports an ABI version + struct layout fingerprint. Whenever an engine update changes the recompiler ABI (for example, the PS2 ABI v2 update for True Hor+ ultrawide projection), the updater detects it automatically and rebuilds only the affected `game.dll` while keeping your saves, settings, mods, and unpacked discs intact.

---

## Highlights & Feature Showcase

### 🏰 4-Panel Gothic Command Hub, Localization, Grimoire Archives & Card Album
<!-- Screenshot slot: Launcher Home / Grimoire Library / Card Album -->
- **Émigré Collection Command Hub (`Shadow Hearts Nocturne.exe`):** Mouse, Keyboard, and XInput Gamepad navigation across all 4 chronicles (*Koudelka 1898*, *Shadow Hearts 1913*, *Covenant 1915*, *From the New World 1929*) with era-specific palettes, animated Judgment Ring crests, a **Cover Art Customization Bar** on each game's Home Hub (`.png`/`.jpg`/`.webp` picker with automatic backup, **Image Art / Gothic Crest** toggle, and **Restore Default Cover**), live trophy/save summaries, playtime tracking, window maximize/resize with saved geometry, a 48-bitmap LRU VRAM cache, and unfocused idle power-saving.
- **Dynamic UTF-8 UI Localization (`assets/lang/`):** Bundled **10 languages** — **English**, **Spanish**, **Italian**, **French**, **German**, **Brazilian Portuguese**, **Japanese**, **Russian**, **Korean**, and **Simplified Chinese** — switchable live from the Launcher titlebar (**Flag** button, plus a `...` folder shortcut) and synced automatically to the in-game `F1` Quick Menu & Trophy Toasts (see [`docs/LOCALIZATION.md`](docs/LOCALIZATION.md) to polish or contribute new languages).
- **1890s Grimoire Archives & Lore Library:** Shelve your own Manga, Strategy Guides, Novels & Lore, or Custom books inside `library\` (and per-game Manuals on each game's Home Hub), browse with animated book/page-flip effects and silk ribbon bookmarks, toggle **Hide Unshelved**, and read directly in the built-in **PDF & CBZ Reader**.
- **Soul Tarot Card Game & Judgment Ring Duel *(Beta — opt-in)*:** Features **602 canonical cards** across the Émigré Collection (69 *Koudelka*, 150 *SH1*, 235 *Covenant*, 148 *FTNW* — main characters, NPCs, beasts/bosses, and **12 Crest Spells**, rendered with 100% procedural gothic tarot art by default + custom card-art pack support), Essence Tarot Draw, a 3D-tilt Card Inspector, a playable 20-card deck **Judgment Ring Duel** minigame inside the Launcher, in-game **`[Square]` NPC Card Duels**, and automatic battle-victory & trophy-unlock card drops across **all 4 games** (gated behind **Experimental / Beta Features**).
- **Built-In Tools Hub:** Stable (`main`) / Nightly (`nightly`) Quick Updater, System Health diagnostics, HD Texture/FMV Pack & Gameplay Mod Manager (with GitHub Mod Catalog browser, per-mod settings UI, drag/reorder, conflict hints), offline `.PKB` extraction & AI upscaling, Director's Cut Upgrader, save bundle export, and screenshot lightbox.

### 🕯 Koudelka (PS1) Native Engine, Visual Remaster & `.glb` 3D Model Swaps
<!-- Screenshot slot: Koudelka D3D11 HD + Visual Remaster / .glb Model Swap -->
- **D3D11 Hardware GPU (`1×`–`8×`) + Software CPU (`1×`–`4×`) + PGXP:** Hardware rasterizer with draw-state caching, D3D11 device-lost recovery, **PGXP Subpixel Vertex Precision + Perspective-Correct UVs** (greatly reduces PS1 polygon wobble and texture warping, with polygon-wide consistency and 2D HUD bleed protection), Nearest / Bilinear / Sharp-Bilinear 3D filtering, and DXGI `ALLOW_TEARING` VSync-Off support.
- **Visual Remaster Pack (Live in `F1 → GRAPHICS`):** Real-time **FXAA**, **AMD FSR 1.0 (EASU)**, **AMD CAS Sharpening**, **Gothic Candlelight Bloom**, **Filmic Gothic Vignette**, **24-Bit Smooth De-Dithering**, CRT Scanlines, and **5 visual presets** (`Raw PS1`, `Gothic Noir`, `Crisp Classic`, `Vibrant HD`, `1898 Candlelight`).
- **Layer 1d High-Poly `.glb` 3D Skinned Model Swaps *(Beta)*:** Drop glTF 2.0 `.glb` character rigs (Meshy.ai, Blender, Mixamo, Rigify — up to 96 bones) into a mod's `models/` folder (e.g., `KoudelkaModelSwap/models/koudelka.glb`) for live 16-bone PS1 GTE-to-HD skeletal retargeting, exact PS1 camera projection, live room vertex lighting, 256-color CLUT hash detection across battles, depth-aware PS1 battle weapon rendering, and live `F1 → MODS` toggling (`coop_safe: true`). Currently supports Koudelka (`koudelka.glb`) in D3D11 Hardware mode.
- **SPU1 Hardware Audio & Saves:** PS1 SPU1 Hardware Reverb (`EON` + `vLOUT`/`vROUT`), 4-tap smooth ADPCM interpolation, 44.1 kHz ADSR & SPU IRQ9, XA-ADPCM playback preserved across Co-op checkpoints, lock-free `SoundPipe` time-stretching, **50-Trophy live tracker**, `PSXSTAT3` save states (10 slots `0–9`), debounced atomic `memcard.mcr` saves, and 4-disc auto-swap.

### 🎨 Shadow Hearts I / II / III (PS2) Native Engine, True Hor+ & Wave G Post-FX
<!-- Screenshot slot: SH1 / SH2 / SH3 True Hor+ Widescreen + Wave G Post-FX -->
- **Locked Native 60 FPS + Low-Latency Judgment Ring Pipeline:** Native 60 Hz frame pacing (PS2 PAL discs auto-detect **50 Hz**, overridable with `--ntsc`) with capped `post_present` queuing and **250 Hz controller polling** for responsive Judgment Ring timing, plus on-demand Turbo Fast-Forward (`Tab` / `F3` / gamepad `L3` toggle & `R3` hold, `1.5×`–`Max`).
- **True Hor+ Widescreen & Ultrawide (ABI v2):** `Auto`, `4:3`, `16:10`, `16:9`, `21:9`, `32:9`, and `Stretch` with dynamic 3D camera projection & frustum clip expansion (auto-enables when leaving `4:3`), **2D HUD & Judgment Ring Pillar-Anchoring** (`Off` / `Ultrawide Only` / `All Widescreen`), and automatic 1:1 field alignment protection for *Shadow Hearts 1*'s pre-rendered backgrounds.
- **High-Resolution Scaling & GPU Tile Binning:** `1×`–`12×` PS2 Launcher slider (and custom internal scale in `F1`), single-pass GPU tile binning (`raster_gpu`), Adaptive Battle Scale, and a 4,096-entry overlay cache.
- **Depth-Aware & Modern Post-Processing (Live in `F1 → Settings → Graphics`):** **SSAO**, **HDR Bloom**, **SSGI Light Bounce**, **Filmic Tone Mapping**, **Gothic Vignette**, **AMD FSR 1.0 (`Off` / `Quality` / `Ultra`)**, **AMD CAS Sharpening**, **FXAA (`Off` / `Fast` / `Quality`)**, **Gothic Color Temperature**, **Cinema Film Grain**, **CRT Aperture Grille / Shadow Mask**, **2D Text Sharpness**, **Mipmap LOD Bias**, and **Photo Mode (`F4`)**.

### ⚔ Shadow Hearts: Covenant — Clean-Room Director's Cut Upgrader *(Beta)*
<!-- Screenshot slot: Covenant Director's Cut Upgrader / Nahash Temple / Deeper Neam Ruins -->
- **Permanent Native Upgrade (Regular & UnDub):** Using your own legally dumped Japanese *Shadow Hearts II: Director's Cut* Disc 1 & Disc 2 ISOs (`SLPS-73214`), permanently upgrade your existing US *Covenant* install into **Director's Cut** (`Regular` with English dub voices, or **`UnDub`** with Japanese battle/field/cutscene voices + US English subtitles).
- **Clean-Room Content & Dungeon Hooks:** Preserves a pristine `.us_orig` baseline for clean Regular ↔ UnDub switching, imports 155 DC-exclusive files (Nahash Temple, Sea of Woods, Deeper Neam Ruins, Dog Shrine, Ring Soul Quizzes, DC opening `DEMO.LSD`, Disc 2 `N125.LSD` with grafted US subtitles, and the 11th "Beautiful Fool" costume), wires US dungeon entry hooks, and incrementally rebuilds `FIELD.BIN` into `game.dll`.
- **Hash-Keyed English `.MSC` Script Translation Engine:** Stores zero copyrighted game text in the repository—automatically translates and 40×3-wraps DC-exclusive `.MSC` scripts on your PC (with local caching, optional curated packs in `assets/dc_translations/`, and an offline US-font ASCII sanitizer fallback).

### 👥 Online & LAN Turn-Authority Co-op Multiplayer *(Beta)*
<!-- Screenshot slot: Co-op Lobby / In-Game Turn Handoff HUD -->
> [!NOTE]
> **Honest Beta Status:** Expect some bugs, though we feel Co-op is in a good place to be considered **"stable enough"** for real playthroughs on ***Koudelka***.
> **Important:** **We have only live-tested multiplayer on *Koudelka* so far—we haven't gotten around to testing Co-op on the *Shadow Hearts* PS2 trilogy (SH1 / SH2 / SH3) yet!** Please expect untested rough edges on SH1/SH2/SH3 and open a GitHub Issue with your `F10` telemetry if you test them.

Play through *Koudelka* (up to 3 players) or *Shadow Hearts I / II / III* (up to 4 players) together over the internet or LAN:
- **Exact Frame-Locked Sync & 0 ms Local Input Authority:** The active player always has **0 ms local input latency** (essential for Judgment Ring timing), while Koudelka spectators run exact `sys.frame_count` lockstep (`pop_exact` + 2× catch-up) designed to keep damage rolls, crits, misses, and enemy formations synchronized across screens.
- **Automatic Turn & Scene Handoffs:**
  - **Koudelka:** Auto-passes control on **Battle Turns** (`Koudelka` / `Edward` / `James`) and **Level-Up Bonus Points**, and syncs Battle Start, Battle Win → Field, Cutscenes / FMVs, and Field Room transfers.
  - **Shadow Hearts II & III *(untested live)*:** Built-in hooks for live **Judgment Ring Callouts** (*Perfect!*, *Strike!*, *Miss!*) and **Relay Combo** baton passing; **SH1** supports manual `F6` pass-the-stick.
- **Resilient Paced Netcode:**
  - Background-threaded **Delta-LZ0** state compression (minimizes frame hitches during handoffs).
  - Paced in-flight UDP window (`~48–52 KB` cap; `~6 Mbps` direct / `~3.4 Mbps` relay) to help reduce residential router bufferbloat.
  - Automatic **Direct UDP hole-punching** with fallback to the public **Nocturne Relay** (`137.131.24.235:47191`, or host your own via `tools/coop_relay/coop_relay.py`).
  - **Anti-Deadlock Safeguards:** Reliable `AuthorityAck` retries, 2.5s silent-peer auto-nudge watchdog, and **Host `F6 ×2` instant force-reclaim**.
  - **Isolated Co-op Campaigns & Shared Trophies:** Saves live under `games\<slug>\coop_saves\<campaign>\` with atomic memory card mirroring (kept separate from your solo saves), plus automatic partner trophy sharing.
  - **Toggleable `F10` Live Debug Telemetry:** Press `F10` anytime for real-time FPS, RTT, Direct vs. Relay status, retransmit %, jitter buffer depth, and event history (`%TEMP%\nocturne_coop_live.txt`, deleted immediately when toggled OFF).

### 🧩 4-Layer Gameplay Mod Engine, Bundled Mods & Mod SDK
<!-- Screenshot slot: Nocturne Mod Studio & SDK / In-Game Mod HUD -->
- **4-Layer Mod Architecture *(Beta)*:**
  - **Layer 1:** Per-mod virtual disc overrides (`files/` on PS2 & Koudelka), HD textures (`texture_packs/` + per-mod `textures/`), HD FMVs (`video_packs/` + per-mod `video/`), and Koudelka 3D `.glb` skinned models (`models/`).
  - **Layer 2:** Standard PCSX2-style `.pnach` hex RAM/code patches (`patches/`).
  - **Layer 3:** Embedded **Lua 5.4** script engine (`scripts/`) with semantic lifecycle hooks (`on_boot`, `on_game_ready`, `on_frame`, `on_battle_win`, `on_ring_result`, `on_ring_perfect`/`hit`/`miss`, `on_hotkey`, `on_setting_changed`), 2D Gothic HUD Canvas, persistent per-mod saves, and live **per-mod settings UI** (Launcher + `F1 → MODS`).
  - **Layer 4:** Opt-in native C++ `.dll` Plugin SDK (`allow_native_plugins = 1`) via [`sdk/nocturne_mod_api.h`](sdk/nocturne_mod_api.h).
- **Official Launcher Mod Catalog (`assets/mods/catalog.json`):** Currently ships **3 Co-op-safe *Koudelka* mods** installable in 1 click from **Launcher → Tools → HD Packs & Mods → Catalog**:
  - `KoudelkaModelSwap` — Optional drop-in high-poly `.glb` 3D character model swap template *(off by default)*
  - `NemetonLantern` (*Nocturne Item Glow Mod* v1.2.2) — 3D pickup glow highlights (`*` hotkey toggle)
  - `NocturneDurabilityMod` (*Nocturne Durability Mod* v1.0.2) — Live menu-selected & equipped weapon durability HUD + low-durability warnings (`8` hotkey toggle)
  - *(Additional experimental/legacy mods in `assets/mods/` — including `DirectorsCutWarpQA`, `NemetonTracker`, `ChronicleUnleashed`, `CrimsonFlow`, `EclipseChallenge`, `PartyVitalsHUD`, and `NocturneQoL` — remain in the repo for manual install/import if desired.)*
- **Nocturne Mod Studio & SDK (`Launch Mod Studio.cmd` — dedicated [`mod-studio`](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/mod-studio) branch):** 8-tab standalone desktop workbench (`Rules & Presets`, `Lua IDE & Settings`, `Memory Patches (.pnach)`, `Assets & Layers`, `RAM Map & C++ SDK`, `Conflicts & Dev Tools`, `Cheats Studio`, `PCSX2 .DDS Converter`) with `--mod-dev` auto hot-reload, `F9` manual reload, `F10` Live Modder Inspector, and 1-click `.nocturne-mod` export. See [`tools/mod_studio/README.md`](tools/mod_studio/README.md).

### 🎯 Judgment Ring Dojo, `F1` Quick Menu, Save States & 310 Trophies
<!-- Screenshot slot: Judgment Ring Dojo / F1 Quick Menu / Trophy Gallery -->
- **Judgment Ring Dojo & Strict Ring Challenge:** Practice Judgment Ring timing right inside the Launcher's **Ring Dojo** across **6 modes** (`Standard`, `Tight`, `Blind`, `Fake`, `Gamble`, `Relay Combo`), and toggle **Live Ring HUD** or **Strict Ring Challenge** in-game for *Covenant* and *From the New World*.
- **`F1` Quick Menu (`Start+Select` on both PS1 & PS2, or `Guide` on PS2):** Live Graphics, Audio (`Master`, `BGM/Core 0`, `SFX/Core 1`, `Chimes`, `Output Device`, `Audio Time-Stretch`), Controls & Co-op, Gameplay Mods, Save State browser (`160×112` thumbnails), Photo Mode (`F4`), and Trophy Gallery. Active controller chords are swallowed on *Koudelka* so `Start+Select` no longer triggers PS1 soft-reset.
- **310 Live Trophies Across the Émigré Collection:** **50** in *Koudelka*, **75** in *Shadow Hearts*, **110** in *Covenant*, and **75** in *From the New World*—with live unlock toasts, captured unlock screenshots, and a filterable Trophy Gallery.
- **Save States & Clean Screenshots (`F12`):** 10 Save State slots (`0`–`9`) on all 4 games (LZ4-compressed + Area Autosave on PS2; fast `PSXSTAT3` slots on Koudelka) plus lossless game-only PNG screenshots saved portably inside `games\<slug>\screenshots\`.

---

## System Requirements

| Component | Minimum | Recommended |
|---|---|---|
| **OS** | Windows 10 64-bit (1903+) | Windows 10 / 11 64-bit |
| **CPU** | 4-core x86-64 (AVX2 helpful for compile) | 6+ cores (faster initial `game.dll` build) |
| **RAM** | 8 GB | 16 GB+ |
| **GPU** | DirectX 11 / 12 / Vulkan capable GPU | Dedicated GPU (4 GB+ VRAM for `4×`–`8×` + HD Packs) |
| **Storage** | ~6–12 GB per installed game + ~2 GB portable toolchain | SSD (faster virtual disc loading & compilation) |
| **Software Needed** | **None!** (Portable Clang, CMake, Ninja, Python, SDL2, wgpu, DXC auto-download) | — |

---

## Quick Start (5 Minutes to Play)

1. **Direct-download [`Nocturne-main-v1.0.0-Win.zip`](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/releases/download/v1.0.0/Nocturne-main-v1.0.0-Win.zip)** and unzip it anywhere on your PC (avoid `C:\Program Files\` to avoid UAC prompts — everything stays 100% portable inside the extracted folder, compatible with **Quiver**).
2. **Double-click `Shadow Hearts Nocturne.exe`** — the built-in **3-Step Setup Walkthrough** opens automatically on first run (no Git, Python, or Visual Studio needed).
3. Click **Scan ROM Folder...** (or pick your legally dumped retail discs manually — `.iso`, `.chd`, `.cso`, or `.bin`/`.cue`), then click **Install & Build Games**.
   *(First-time installs automatically download the portable toolchain inside `tools\portable\`.)*
4. Wait for the one-time local `game.dll` build to finish, then click **PLAY** from the **Soul Chronicle Hub**!

---

## Complete Step-by-Step Tutorials

Click any tutorial below to expand it (all Table of Contents links jump directly to the matching section).

<a id="tutorial-install"></a>
<details>
<summary><b>1. Fresh Install Walkthrough (No Git or Visual Studio Required)</b></summary>

1. Direct-download [**`Nocturne-main-v1.0.0-Win.zip`**](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/releases/download/v1.0.0/Nocturne-main-v1.0.0-Win.zip) (or browse [all Releases](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/releases)) and unzip it anywhere outside `C:\Program Files\` (e.g., `C:\ShadowHeartsNocturne` or `D:\Games\ShadowHeartsNocturne`).
2. Double-click **`Shadow Hearts Nocturne.exe`** — the native **3-Step Setup Walkthrough** opens automatically when no games are installed yet.
3. **Step 1 — Scan or Pick Your Retail Discs:** Click **Scan ROM Folder...** to auto-identify all 4 games (and optional JP `SLPS-73214` Director's Cut ISOs for *Covenant*) directly by disc header, or browse individual discs manually.
4. **Step 2 — Review & Build:** Click **Install & Build Games**. On a fresh PC, the Launcher automatically downloads the portable toolchain (`tools\portable\`) inside your Nocturne folder, unpacks and verifies each disc, translates it to C++20, and compiles `games\<slug>\game.dll`.
5. **Step 3 — Play:** Once finished, jump straight into the **Soul Chronicle Hub** and click **PLAY**! *(You can also run the classic CLI installer `Install Shadow Hearts Nocturne.cmd` or `Shadow Hearts Nocturne Setup.cmd` if you prefer terminal setup.)*

</details>

<a id="tutorial-discs"></a>
<details>
<summary><b>2. Preparing & Verifying Your Disc Images</b></summary>

**Supported Base Retail Discs (NTSC-U & PAL):**

| Game | Supported Serial(s) | Accepted Formats |
|---|---|---|
| **Koudelka** | NTSC-U: `SLUS_010.51` (D1), `SLUS_011.00` (D2), `SLUS_011.01` (D3), `SLUS_011.02` (D4) · PAL: `SLES_028.97`–`329.01` *(unpacker recognized; PAL overlays WIP)* | `.bin`+`.cue` (Mode 2/2352), `.chd` |
| **Shadow Hearts** | NTSC-U: `SLUS_203.47` · PAL: `SLES_506.77`, `SLES_508.22` | `.iso`, `.chd`, `.cso`, `.bin`+`.cue` |
| **Shadow Hearts: Covenant** | NTSC-U: `SLUS_210.41` (D1), `SLUS_210.44` (D2) · PAL: `SLES_820.30` (D1), `SLES_820.31` (D2) | `.iso`, `.chd`, `.cso`, `.bin`+`.cue` |
| **Shadow Hearts: From the New World** | NTSC-U: `SLUS_213.26` · PAL: `SLES_547.11` | `.iso`, `.chd`, `.cso`, `.bin`+`.cue` |

**Optional Japanese Disc (Covenant Director's Cut Upgrader ONLY):**
- **Shadow Hearts II: Director's Cut (NTSC-J):** `SLPS_732.14` (Disc 1 & Disc 2, raw `.iso`—used alongside an existing US *Covenant* install; see [Tutorial 5](#tutorial-directors-cut)).

**Optional Fan-Translation Patching (`xdelta3`):**
- Pass `--patch <file.xdelta>` (SH1 / SH3) or `--patch1 <d1.xdelta> --patch2 <d2.xdelta>` (SH2: Covenant) to patch clean Redump ISOs non-destructively (supports `.xdelta`, `.xdelta3`, `.vcdiff`; see [`docs/LOCALIZATION.md`](docs/LOCALIZATION.md)). PS2 PAL discs auto-default to 50 Hz (`--ntsc` overrides for 60 Hz patches); NTSC-U RAM-address achievements and mods remain dormant on PAL/relocated discs.

**Tips:**
- **Smart Folder Scan:** Put your discs in one folder (subfolders up to 4 levels deep are scanned) and let Step 3 auto-detect each disc from `SYSTEM.CNF` / PS1 headers.
- **CHD files:** Native multi-threaded `chdunpack` handles ZSTD, LZMA, zlib, and FLAC `.chd` images automatically for all base game builds.
- **Multi-disc deduplication:** Identical files across discs are deduplicated automatically (NTFS hardlinks on *Covenant*; shared virtual manifest on *Koudelka*), and disc swapping happens automatically in-game.

</details>

<a id="tutorial-updating"></a>
<details>
<summary><b>3. Updating (Quick Updates & Stable vs. Nightly)</b></summary>

### From Inside the Launcher (1-Click)
1. Open **`Shadow Hearts Nocturne.exe`**.
2. Go to **Tools → Updates**.
3. Choose your channel:
   - **Stable (`main`):** More thoroughly tested Beta releases.
   - **Nightly (`nightly`):** Latest Beta features, fixes, and experiments.
4. Click **Quick Update — Restarts Launcher**:
   - Downloads SHA-256-verified shared engine binaries (`Shadow Hearts Nocturne.exe`, `engine\nocturne_ps2.exe`, `engine\nocturne_psx.exe`), upgrades official bundled mods (preserving your `settings.json`), checks `game.dll` ABI compatibility, and restarts.
   - When an update bumps the recompiler ABI (such as PS2 ABI v2 for True Hor+ ultrawide), a progress console automatically opens to rebuild only the affected `game.dll` module(s) while preserving your saves, keys, and mods.

### From Command Line
```powershell
.\tools\portable\python\python.exe scripts\nocturne_update.py --channel nightly
```

</details>

<a id="tutorial-direct-launch"></a>
<details>
<summary><b>4. Direct Launch & Steam Shortcuts (<code>--play</code>)</b></summary>

Launch any game directly through `Shadow Hearts Nocturne.exe` without opening the launcher GUI—great for **Desktop shortcuts**, **Steam (Add a Non-Steam Game)**, or **Playnite / LaunchBox**:

```text
"C:\ShadowHeartsNocturne\Shadow Hearts Nocturne.exe" --play koudelka
"C:\ShadowHeartsNocturne\Shadow Hearts Nocturne.exe" --play sh1
"C:\ShadowHeartsNocturne\Shadow Hearts Nocturne.exe" --play sh2
"C:\ShadowHeartsNocturne\Shadow Hearts Nocturne.exe" --play sh3
```

**Optional flags:**
- `--fullscreen` or `--window` — Override your saved fullscreen preference.
- `--slot <0-9|auto>` *(alias: `--load-slot`)* — Boot straight into a save state slot or latest Area Autosave (e.g., `--play sh2 --slot auto`).

</details>

<a id="tutorial-directors-cut"></a>
<details>
<summary><b>5. Shadow Hearts: Covenant — Director's Cut Permanent Upgrader (Regular & UnDub) <i>(Beta)</i></b></summary>

> **Beta Feature:** Please report any script formatting, dialogue, audio, or dungeon-transition bugs you hit on [GitHub Issues](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/issues)!

**Requirements:**
1. An existing installed US **Shadow Hearts: Covenant** (`games\sh2-covenant\disc1_files\` and `disc2_files\`).
2. Your legally dumped Japanese **Shadow Hearts II: Director's Cut** Disc 1 & Disc 2 ISOs (`SLPS-73214` / `SLPS_732.14`, raw `.iso` or `.bin`).

**Two Editions Supported (switchable anytime thanks to preserved `.us_orig` backups):**
- **Regular:** US English dub voices + all Director's Cut content (155 DC-only files: Nahash Temple, Sea of Woods, Deeper Neam Ruins, Dog Shrine, Ring Soul Quizzes, DC opening `DEMO.LSD`, Disc 2 `N125.LSD` with grafted US subtitles, 11th "Beautiful Fool" costume, and localized English `.MSC` scripts).
- **UnDub:** Everything in Regular **plus** Japanese voices across battle SE, field SE, and 48 kHz cutscene tracks, while keeping US English subtitles and UI.

**How to Run It:**
- **Inside the Launcher:** Select *Shadow Hearts: Covenant* → **Tools → System Health** → click **Upgrade Covenant to Director's Cut (Scan JP ISOs)**. The Launcher closes cleanly, runs the upgrade & incremental `game.dll` rebuild, and relaunches automatically.
- **Via Setup CLI:** Run `Shadow Hearts Nocturne Setup.cmd` → **`[D]` Upgrade Covenant to Director's Cut** (or `"Shadow Hearts Nocturne Setup.cmd" upgrade-sh2-dc`).
- **During Fresh Setup:** Place your `SLPS-73214` ISOs in the same folder you scan in Step 3 of the Setup Walkthrough and you'll be prompted to choose Regular, UnDub, or Keep US.
- **QA Testing Tip:** Copy or import the repo's **`DirectorsCutWarpQA`** mod (`assets/mods/sh2-covenant/DirectorsCutWarpQA` → `games\sh2-covenant\mods\DirectorsCutWarpQA`, then enable in **Launcher → Tools → HD Packs & Mods → Mods** or `F1 → Gameplay Mods`) to warp straight from the Title Screen's `NEW GAME` option into Nahash Temple, Deeper Neam Ruins, Sea of Woods, Dog Shrine, or Ring Soul Quiz without touching your real saves.

</details>

<a id="tutorial-model-swap"></a>
<details>
<summary><b>6. Koudelka — High-Poly <code>.glb</code> 3D Skinned Model Swaps <i>(Beta)</i></b></summary>

> **Beta Feature:** Currently supports **Koudelka** (`koudelka.glb`) when running with the **D3D11 Hardware GPU** renderer. Rig proportions and lighting vary by community model—feedback and test reports are very welcome!

1. Open **`Shadow Hearts Nocturne.exe`** → select **Koudelka** → ensure **Renderer** is set to **D3D11 Hardware GPU** in **Settings**.
2. Install the optional **`KoudelkaModelSwap`** template from **Launcher → Tools → HD Packs & Mods → Catalog** *(optional & OFF by default)*, then drop your rigged glTF 2.0 `.glb` model (e.g., from Meshy.ai, Blender, Mixamo, or Rigify — up to 96 bones) into:
   ```text
   games\koudelka\mods\KoudelkaModelSwap\models\koudelka.glb
   ```
3. Enable **`KoudelkaModelSwap`** in **Launcher → Tools → HD Packs & Mods → Mods** or live in-game via **`F1 → MODS`**.
4. In `--mod-dev` mode, press **`F9`** to hot-reload updated `.glb` exports without restarting Koudelka.
5. **Co-op Friendly:** Model swaps are visual-only (`"coop_safe": true`), so they do not alter gameplay RAM or affect Co-op sync.

</details>

<a id="tutorial-hd-textures"></a>
<details>
<summary><b>7. HD Texture Packs, Offline <code>.PKB</code> Extraction & AI 4× Upscaling</b></summary>

### Installing Community HD Texture Packs
1. Place each texture pack in its own subfolder under `games\<slug>\texture_packs\<PackName>\` *(legacy `games\<slug>\mods\textures\` and per-mod `mods\<Mod>\textures\` are also loaded)*.
2. Open **`Shadow Hearts Nocturne.exe`** → **Tools → HD Packs & Mods → Textures**.
3. Toggle packs on/off and adjust priority order (higher packs override lower ones).
4. In-game, press **`F1 → Settings → [BETA] HD Packs → HD Texture Packs`** to toggle live, or **Reload HD Texture & FMV Packs** to reload edits without restarting.

### Creating Your Own AI 4× HD Texture Pack (1-Click — SH1 / SH2 / SH3)
1. In the Launcher, go to **Tools → HD Packs & Mods**.
2. Click **Extract Disc Textures (Offline `.PKB`)** to dump textures from your unpacked disc into `games\<slug>\dumps\textures\`.
3. Click **AI 4× Texture Upscale** (auto-downloads `realesrgan-ncnn-vulkan` and writes a ready-to-enable pack into `texture_packs\`).

</details>

<a id="tutorial-hd-fmvs"></a>
<details>
<summary><b>8. HD FMV Packs & AI Video Upscaling</b></summary>

1. Place hardware-decoded `.mp4` replacement cutscenes into `games\<slug>\video_packs\<PackName>\` *(legacy `games\<slug>\mods\fmv\` and per-mod `mods\<Mod>\video\` are also supported)*.
2. Toggle **HD Video Packs** in **Launcher → Tools → HD Packs & Mods** or **`F1 → Settings → [BETA] HD Packs → HD FMV Cutscenes`**.
3. To upscale your own cutscenes for SH1 / SH2 / SH3, use the 1-click **Dump & AI Upscale FMVs** button (`2×` / `3×` / `4×` via `Real-ESRGAN` + `ffmpeg`) in **Launcher → Tools → HD Packs & Mods**.

</details>

<a id="tutorial-mods"></a>
<details>
<summary><b>9. Gameplay Mods, Bundled Catalog & Nocturne Mod Studio & SDK <i>(Beta)</i></b></summary>

Shadow Hearts: Nocturne includes a **4-Layer Gameplay Mod Engine** across PS2 and Koudelka PS1:
- **Layer 1:** Per-mod virtual disc overrides (`files/` on PS2 & Koudelka), HD textures (`texture_packs/` + per-mod `textures/`), HD FMVs (`video_packs/` + per-mod `video/`), and Koudelka 3D `.glb` models (`models/`).
- **Layer 2:** Standard PCSX2-style `.pnach` RAM & code patches (`patches/`).
- **Layer 3:** Embedded **Lua 5.4** scripts (`scripts/`) with semantic hooks (`on_boot`, `on_game_ready`, `on_frame`, `on_battle_win`, `on_ring_result`, `on_ring_perfect`/`hit`/`miss`, `on_hotkey`, `on_setting_changed`), Gothic 2D Canvas HUD, persistent per-mod saves, and live configurable settings.
- **Layer 4:** Opt-in Native C++ `.dll` Plugin SDK (`allow_native_plugins = 1`) via [`sdk/nocturne_mod_api.h`](sdk/nocturne_mod_api.h).

**Installing & Configuring Mods (Players):**
1. Open **`Shadow Hearts Nocturne.exe`** → **Tools → HD Packs & Mods**:
   - Browse the **Catalog** tab to 1-click install any of the **3 official cataloged Koudelka mods** (`KoudelkaModelSwap`, `NemetonLantern`, `NocturneDurabilityMod`). *(Additional experimental/legacy mods in `assets/mods/` — such as `NemetonTracker`, `ChronicleUnleashed`, `DirectorsCutWarpQA`, `CrimsonFlow`, `EclipseChallenge`, `PartyVitalsHUD`, and `NocturneQoL` — can also be imported manually.)*
   - Or click **Import `.zip / .nocturne-mod`** to install community mods.
2. Enable, reorder, or customize per-mod settings right in the Launcher—or toggle & adjust settings live in-game via **`F1 → Gameplay Mods`** (PS2) / **`F1 → MODS`** (Koudelka).

**Creating Mods (Modders & Developers):**
- Read the [**Modder's Handbook (`docs/MODDING_GUIDE.md`)**](docs/MODDING_GUIDE.md) and [`tools/mod_studio/README.md`](tools/mod_studio/README.md), then launch **`Launch Mod Studio.cmd`** for the 8-tab visual + Lua 5.4 + `.pnach`/PS1 Cheats + PCSX2 `.DDS` Converter + C++ SDK workbench with `--mod-dev` auto hot-reload, `F9` reload, `F10` Live Modder Inspector, and `.nocturne-mod` packaging.

</details>

<a id="tutorial-coop"></a>
<details>
<summary><b>10. Online & LAN Turn-Authority Co-op Multiplayer <i>(Beta)</i></b></summary>

> **Beta Status:** Expect some bugs, though we consider Co-op **"stable enough"** for real playthroughs on ***Koudelka***. **We have only live-tested multiplayer on *Koudelka* so far—we haven't tested Co-op on the *Shadow Hearts* PS2 trilogy yet!** Please report any issues you encounter (with `F10` telemetry attached) on GitHub Issues.

### Hosting a Co-op Session
1. Open **`Shadow Hearts Nocturne.exe`**, select your game, and open the **Co-op Lobby** tab.
2. Enter your **Player Name** and a **Campaign Name** (Co-op saves live in `games\<slug>\coop_saves\<campaign>\`, kept separate from your solo saves).
3. Assign party character slots (`P1–P3` for Koudelka; `P1–P4` for Shadow Hearts).
4. Click **Host Room** — a 6-character **Room Code** is generated via the public Nocturne Relay (`137.131.24.235:47191`, or clear the Relay field for LAN-only / point to your own `tools/coop_relay/coop_relay.py`).
5. Share the Room Code with your friends. Once everyone is connected and ready, click **Launch Together**!

### Joining a Friend's Session
1. Make sure all players are on the **same update commit** (click **Quick Update** in **Tools → Updates**).
2. Open the **Co-op Lobby** tab for the same game, enter the **Room Code** (or host IP:port on LAN), and click **Join Room**.
3. When the host clicks **Launch Together**, your game boots automatically, attempts **Direct UDP** hole-punching (falling back to Relay if needed), and syncs!

### In-Game Co-op Controls
- **`F6` (Pass-the-Stick):** Hand control to the next player, or request control back. **Host `F6 ×2` (double-tap within 3s)** force-reclaims control immediately.
- **`F7` (Emote Pings):** Cycle quick Co-op Emote Pings during a session.
- **`F10` (Debug HUD & Live Telemetry):** Toggles the corner FPS/Co-op HUD and live 1 Hz telemetry (`%TEMP%\nocturne_coop_live.txt`, deleted immediately when toggled OFF).
- **`F1 → Settings → Controls & Disc` (PS2):** Toggle Auto Battle-Turn, Relay Combos, Co-op HUD, Emote Pings, Party Slot Owners, or trigger a manual **Resync**.

</details>

<a id="tutorial-saves"></a>
<details>
<summary><b>11. Save Management, Memory Cards, Save States & Backups</b></summary>

- **In-Game Memory Cards:**
  - **PS2 games:** `games\<slug>\memcard.ps2` (standard 8 MB PS2 memory card with ECC — compatible with PCSX2 / MyMC).
  - **Koudelka (PS1):** `games\koudelka\memcard.mcr` (standard 128 KB PS1 memory card — debounced atomic writes, compatible with DuckStation / MemcardRex).
  - Rotating automatic backups are stored in `games\<slug>\backups\`.
- **Save States (`Ctrl + Numpad 0–9` Save · `Shift + Numpad 0–9` Load):**
  - Stored in `games\<slug>\states\` (`slot_0.state` through `slot_9.state`).
  - Press **`Ctrl + Numpad 0`–`9`** anytime to quick-save directly to that slot; press **`Shift + Numpad 0`–`9`** to quick-load that slot (automatically syncing Co-op partners).
  - **PS2 games** use LZ4-compressed states with live `160×112` thumbnails and optional **Area Autosave** (`autosave.state`, written on area transitions while avoiding mid-battle/cutscene saves).
  - **Koudelka (PS1)** uses fast uncompressed **`PSXSTAT3`** states (`slot_0.state`–`slot_9.state`, no automatic area-autosave yet).
- **Backup & Export:** Use **Saves** or **Tools → System Health → Export Full Save & State Bundle (`.nocturne-save.zip`)** in `Shadow Hearts Nocturne.exe` to back up your saves before testing new Nightly builds.

</details>

<a id="tutorial-vu1"></a>
<details>
<summary><b>12. Baking Captured VU1/VU0 Vector Microprograms (PS2)</b></summary>

PS2 games dynamically upload small vector microprograms to VU1/VU0 during gameplay. Nocturne automatically compiles unseen vector programs in the background (`vu1-live\`) so gameplay stays responsive.

To bake all captured VU1/VU0 programs directly into your `games\<slug>\game.dll`:
1. Open **`Shadow Hearts Nocturne.exe`** → **Tools → System Health** (for SH1, SH2, or SH3).
2. Check **VU1 Microprogram Cache** — if unbaked captures are listed, click **Bake Captured VU1 Programs** (or run option `[9]` in `Shadow Hearts Nocturne Setup.cmd`).
3. Takes ~5–15 seconds and avoids re-compiling those captured programs on future runs.

</details>

<a id="tutorial-controls"></a>
<details>
<summary><b>13. Controls, Gamepad Setup & Full Keyboard Shortcuts</b></summary>

### Gamepad Support
- Plug-and-play **XInput** (Xbox 360 / One / Series), **DualShock 4 / DualSense**, **Switch Pro**, and **DirectInput** controllers via SDL2 (with hot-plug/removal handling).
- Open **`F1 → Settings → Controls → Remap Keyboard & Mouse Controls`** (PS2) or **`F1 → CONTROLS`** (Koudelka) — or edit `games\<slug>\keys.ini` — to customize bindings.

### Universal Shortcuts

> **Clean Key Layout:** Engine & Launcher actions live on **`F1`–`F12`**, Save States live on **`Ctrl + Numpad 0–9`** (Save) and **`Shift + Numpad 0–9`** (Load), and Game / Mod shortcuts live on the **top number row (`1`–`9`, `0`)** above the letters.

| Key / Combo | PS2 (*SH1 / SH2 / SH3*) | PS1 (*Koudelka*) |
|---|---|---|
| **`F5` / `F8`** | Quick Save / Quick Load active Slot `0`–`9` | Quick Save / Quick Load active Slot `0`–`9` |
| **`Ctrl + Numpad 0`–`9`** | Quick Save directly to Slot `0`–`9` | Quick Save directly to Slot `0`–`9` |
| **`Shift + Numpad 0`–`9`** | Quick Load Slot `0`–`9` *(syncs Co-op partners)* | Quick Load Slot `0`–`9` *(syncs Co-op partners)* |
| **`F1`** *(or `Start+Select` on PS1 & PS2 / `Guide` on PS2)* | Open / close **Quick Menu Hub** | Open / close **Quick Menu Hub** *(swallowed from game)* |
| **`F2`** | Cycle picture filter / look (6 styles) | Toggle CRT Scanlines (`0%` / `25%`) |
| **`F3`** *(or gamepad **`L3`**)* | Toggle **Turbo Fast-Forward** *(disabled in Co-op)* | Toggle **Turbo Fast-Forward** *(disabled in Co-op)* |
| **`Tab`** / gamepad **`R3`** *(hold)* | Hold Turbo *(in-game)* · Reveal Secrets *(Trophies)* · Hide HUD *(Photo Mode)* | Hold Turbo *(in-game)* · Hide HUD *(Photo Mode)* |
| **`F4`** | Toggle **Photo Mode** (freeze, frame-step, 2D pan/zoom/tilt, hide 2D HUD) | Toggle **Photo Mode** (freeze, frame-step, 2D pan/zoom/tilt, hide 2D HUD) |
| **`F6`** | Previous Save Slot *(or Co-op Pass Control; `F6 ×2` Host = force-reclaim)* | Previous Save Slot *(or Co-op Pass Control; `F6 ×2` Host = force-reclaim)* |
| **`F7`** | Next Save Slot *(or Co-op Cycle Emote Ping)* | Next Save Slot *(or Co-op Cycle Emote Ping)* |
| **`F9`** | Write diagnostic problem report *(or reload mods in `--mod-dev`)* | Reload mods in `--mod-dev` mode |
| **`F10`** | Toggle **Corner FPS HUD + Co-op Telemetry** *(or Mod Inspector in `--mod-dev`)* | Toggle **Corner FPS HUD + Co-op Telemetry** *(or Mod Inspector in `--mod-dev`)* |
| **`F11`** *(or `Alt+Enter`)* | Toggle Borderless Fullscreen | Toggle Borderless Fullscreen |
| **`F12`** | Clean game-only PNG screenshot | Clean game-only PNG screenshot |
| **`1`–`9`, `0`** *(top number row)* | Game & Lua Mod shortcuts (`5`: `NocturneQoL`, `7`: `PartyVitalsHUD`, `9`: `DirectorsCutWarpQA`) | Game & Lua Mod shortcuts (`8`: `NocturneDurabilityMod` / `NemetonTracker`) |
| **`*`** *(Numpad `*` / `Shift+8`)* | Forwarded to Lua mod `on_hotkey("*")` | Forwarded to Lua mod `on_hotkey("*")` *(e.g. `NemetonLantern`)* |
| **`Q` / `E`** *(or `L1` / `R1`)* | Switch Quick Menu tabs / Trophy tiers | Switch Quick Menu tabs |

> **Customizable Controller Chords (`keys.ini`):** Override `hotkey_menu_pad` (default `Start+Select`), `hotkey_ffw_toggle_pad` (default `L3`), or `hotkey_ffw_hold_pad` (default `R3`) in `games\<slug>\keys.ini` using any `+`-joined button chord (e.g., `L1+R1+Start` or `None`).

</details>

---

## Troubleshooting & FAQ

<details>
<summary><b>Windows SmartScreen says "Windows protected your PC" when running the installer</b></summary>

This is expected for any unsigned indie `.cmd` or `.exe` downloaded from GitHub:
- Click **More info** → **Run anyway**.
- `Install Shadow Hearts Nocturne.cmd` is a plain-text batch/PowerShell script—right-click → **Edit in Notepad** to inspect every line before running it.

</details>

<details>
<summary><b>Windows Defender / Antivirus flags <code>game.dll</code>, <code>clang++.exe</code>, or <code>Shadow Hearts Nocturne.exe</code></b></summary>

Because the setup compiles unsigned native binaries (`game.dll`) locally on your PC, antivirus heuristics can occasionally quarantine them or slow down compilation.
- **Fix:** Add your install folder (e.g., `C:\ShadowHeartsNocturne`) to **Windows Security → Virus & threat protection → Exclusions → Add a folder**.
- If a file was quarantined, restore it or run `Shadow Hearts Nocturne Setup.cmd` → **`[T]` Repair Toolchain**.

</details>

<details>
<summary><b>"Disc image not recognized" or wrong region (PAL / NTSC-J / Fan Translations)</b></summary>

Supported base retail disc dumps (**NTSC-U** and **PAL**):
- **Koudelka:** NTSC-U `SLUS-01051` / `01100` / `01101` / `01102` *(PAL `SLES-02897`–`32901` are recognized by the unpacker, though PAL overlay addresses are still WIP)*
- **Shadow Hearts:** NTSC-U `SLUS-20347` · PAL `SLES-50677`, `SLES-50822`
- **Shadow Hearts: Covenant:** NTSC-U `SLUS-21041` / `SLUS-21044` · PAL `SLES-82030` / `SLES-82031`
- **Shadow Hearts: From the New World:** NTSC-U `SLUS-21326` · PAL `SLES-54711`

**Notes on PAL, NTSC-J & Fan Translations:**
- **PS2 PAL discs** automatically default to 50 Hz pacing (`--ntsc` overrides for 60 Hz patches) and use dynamic overlay discovery for SH2/SH3. NTSC-U RAM-address achievements and gameplay mods remain dormant on PAL/relocated binaries.
- **Fan translations (`.xdelta` / `.xdelta3` / `.vcdiff`):** Pass `--patch <file.xdelta>` (SH1 / SH3) or `--patch1 <d1.xdelta> --patch2 <d2.xdelta>` (SH2: Covenant) — see [`docs/LOCALIZATION.md`](docs/LOCALIZATION.md).
- **NTSC-J exception:** Japanese *Shadow Hearts II: Director's Cut* (`SLPS-73214`, Disc 1 & 2 `.iso`) is accepted by the **Covenant Director's Cut Upgrader** on top of an existing US *Covenant* install. Other Japanese (`SLPS-*`/`SLPM-*`) dumps are not supported yet.

</details>

<details>
<summary><b>Koudelka <code>.bin</code>/<code>.cue</code> fails to unpack or has missing audio/FMV</b></summary>

- Make sure you have **all 4 discs** in `.bin`/`.cue` (Mode 2/2352 raw sector dumps) or `.chd` format—truncated 2048-byte `.iso` rips of PS1 games strip XA audio/STR video subheaders and will fail verification.
- Keep each `.cue` in the same folder as its matching `.bin` file(s).

</details>

<details>
<summary><b>Black screen, DX12/Vulkan crash, or low VRAM warning on launch</b></summary>

1. Update your GPU drivers (NVIDIA / AMD / Intel).
2. Check **Launcher → Tools → System Health** to verify `dxcompiler.dll` and `dxil.dll` are present (if missing, run `Shadow Hearts Nocturne Setup.cmd` → **`[T]` Repair Toolchain**).
3. Try lowering **Resolution Scale** (`2×` or `4×`) or switching **GPU API** (`Vulkan` ↔ `Direct3D 12`) in **Launcher → Settings → Graphics** (or `F1 → Settings → Graphics`).
4. For Koudelka PS1, you can also switch **Renderer** between **D3D11 Hardware GPU** and **Software CPU** in the Launcher or `F1 → GRAPHICS`.

</details>

<details>
<summary><b>Audio crackling or Judgment Ring feeling slightly off</b></summary>

- Enable **Audio Time-Stretch** (`F1 → Settings → Audio`) for smooth pitch-locked audio during minor frame dips.
- Normal gameplay is locked to **native 60 FPS** (50 Hz PAL) so audio and Judgment Ring timing stay consistent. For lowest Judgment Ring input latency, try **Present Mode → Immediate (VSync Off)** in `F1 → Settings → Graphics`.

</details>

<details>
<summary><b>Co-op won't connect or screens drift out of sync</b></summary>

1. Verify all players are on the **exact same update commit** (**Launcher → Tools → Updates → Quick Update**).
2. Allow `Shadow Hearts Nocturne.exe`, `engine\nocturne_ps2.exe`, and `engine\nocturne_psx.exe` through **Windows Defender Firewall**.
3. Confirm both players use the same **Relay URL** in the Co-op Lobby (default: `137.131.24.235:47191`, or clear it for LAN-only).
4. In-game, press **`F6 ×2`** on Host to force-reclaim control anytime, or trigger **Resync** from `F1` / reload a save state with `Shift + Numpad 0–9`.
5. Remember: Co-op is in **Beta** and has only been live-tested on **Koudelka** so far—press **`F10`** and attach `%TEMP%\nocturne_coop_live.txt` to a GitHub Issue if you hit a desync!

</details>

<details>
<summary><b>Controller not detected or double-inputs</b></summary>

- If running alongside Steam, disable **Steam Input Desktop Configuration** (or launch via Steam using `--play <game>`).
- Connect your controller *before* launching the game, or unplug/replug—SDL2 handles hot-plugging automatically.
- Check button mappings in `F1 → Settings → Controls` (PS2) or `F1 → CONTROLS` (Koudelka).

</details>

<details>
<summary><b>Where are logs & how do I report a bug?</b></summary>

1. Press **`F9`** in PS2 games (or open `games\<slug>\logs\`) to grab the latest log file. For Co-op issues, press **`F10`** to capture live telemetry in `%TEMP%\nocturne_coop_live.txt`.
2. Open a [GitHub Issue](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/issues) with:
   - Which game (and whether Director's Cut / mods / Co-op were active)
   - Your commit hash (**Launcher → Tools → Updates**)
   - Your Windows version & GPU
   - Steps to reproduce + log / telemetry file

</details>

---

## Folder Layout Reference

```text
ShadowHeartsNocturne\
├── Shadow Hearts Nocturne.exe      # Unified 4-Game Gothic Launcher, Archives & Card Album
├── Shadow Hearts Nocturne Setup.cmd# Interactive Setup, Updater, DC Upgrader & Repair CLI
├── Launch Mod Studio.cmd           # 8-Tab Visual / Lua 5.4 / Cheats / .DDS / C++ Mod Workbench
├── launcher.ini                    # Global launcher preferences, UI language & Co-op defaults
├── install_config.json             # Update channel, compile threads & installed commit stamp
├── bug_reports\                    # Portable privacy-scrubbed diagnostic .md bug reports
├── logs\                           # Setup Wizard & Director's Cut Upgrader logs
├── SDL2.dll, dxcompiler.dll, ...   # Shared runtime DLLs (zero duplicates per game)
├── assets\lang\                    # Dynamic UTF-8 JSON UI language packs (en, es, it, fr, de, pt-BR, ja)
├── library\                        # Your Grimoire Archives PDFs & CBZs (Manga/Guides/Novels)
├── engine\
│   ├── nocturne_ps2.exe            # Shared PS2 engine (runs SH1, SH2, SH3)
│   ├── nocturne_psx.exe            # Shared PS1 engine (runs Koudelka)
│   └── nocturne_texconv.exe        # Native multi-threaded PCSX2 .dds/.png texture pack converter
└── games\
    ├── shared\mods\                # Cross-game bundled & community mods (CrimsonFlow, QoL, etc.)
    ├── koudelka\
    │   ├── game.dll                # Locally compiled Koudelka AOT module
    │   ├── disc_files\             # Deduplicated 4-disc virtual library
    │   ├── memcard.mcr             # 128 KB PS1 Memory Card (atomic saves)
    │   ├── keys.ini                # Per-game video, audio & control settings
    │   ├── cheats\                 # Drop-in PS1 GameShark .txt/.cht cheat files (Beta)
    │   ├── states\                 # PSXSTAT3 save states (slot_0..9.state)
    │   ├── coop_saves\             # Isolated Co-op campaigns & mirrored memcards
    │   ├── achievements.json       # Koudelka 50-trophy progress
    │   └── screenshots\ & mods\ & backups\ & logs\
    ├── sh1\                        # Shadow Hearts (1913) — game.dll, disc_files\, memcard.ps2, screenshots\...
    ├── sh2-covenant\               # Covenant (1915) — game.dll, disc1_files\, disc2_files\, dc_upgrade.json...
    └── sh3-ftnw\                   # From the New World (1929) — game.dll, disc_files\, memcard.ps2, screenshots\...
```

---

## Building & Testing From Source (Developers)

Requires **Clang (`llvm-mingw`) with C++20**, **CMake 3.20+**, and **Ninja** (all bootstrapped automatically by `scripts/portable.ps1`). MSVC and GCC are unsupported due to Clang vector builtins (`__builtin_elementwise_min`, `__builtin_reduce_or`).

Automated CI (`.github/workflows/ci.yml`) builds **25 CTest C++ targets** (running **23** in CI while skipping the 2 multi-minute GS stress suites) + **10 Python regression & validation scripts** (**33 suites on Windows CI; 35 locally**) on every push to `main` and `nightly`, and `.github/workflows/release-engine.yml` publishes SHA-256-verified prebuilt Windows shared engine updates automatically.

```powershell
# 1. Load portable toolchain onto PATH (required for windres + clang++)
. .\tools\portable\env.ps1

# 2. Configure & build the shared engine + launcher (zero game discs required!)
cmake -S . -B build/engine -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++ `
  -DPS2_WGPU_DIR="$PWD/third_party/wgpu-native" -DCMAKE_PREFIX_PATH="$PWD/third_party/sdl2"
ninja -j 1 -C build/engine sh2launcher nocturne_ps2 nocturne_psx

# 3. Build & run all 25 disc-free C++ regression suites via CTest
ninja -j 2 -C build/engine `
  eerecomp vurecomp psxrecomp chdunpack ps2runtime psxruntime `
  ps2thbasetest ps2sifcmdtest ps2savetest ps2discinputtest ps2iopboundstest `
  ps2vuregtest ps2queuestresstest ps2vucleanuptest ps2decodecachetest `
  ps2drawsetuptest ps2tilelisttest ps2trustedtest ps2pacetest ps2displaylinestest `
  psxgtetest psxrecomptest psxdisctest psxgpusputest ps2launchertest ps2cooptest `
  ps2widescreentest mod_engine_test ps2hotkeystest ps2i18ntest ps2gamedlltest
ctest --test-dir build/engine --output-on-failure

# 4. Run Python recompiler, CHD, updater, Director's Cut, fan-translation & i18n checks
$PY = ".\tools\portable\python\python.exe"
foreach ($t in @("analysis_tailcall","elf_bss","codegen_fallthrough","codegen_labels")) {
  & $PY "tests/$t.py" --recompiler build/engine/eerecomp.exe
}
& $PY tests/vurecomp_incremental.py --vurecomp build/engine/vurecomp.exe
& $PY tests/chd_check.py --chdunpack build/engine/chdunpack.exe
& $PY tests/nocturne_update_test.py
& $PY tests/sh2_dc_test.py
& $PY tests/fan_translation_test.py
& $PY scripts/check_lang.py --strict
```

For deep engine architecture notes (`SDRV_IOP`, `IOPUTY`, `FIO`, `MWo3` overlays, GPU tile binning, `SSHSys::DiskChange`), see [`SHADOW_HEARTS_COVENANT.md`](SHADOW_HEARTS_COVENANT.md), [`docs/MODDING_GUIDE.md`](docs/MODDING_GUIDE.md), and [`docs/LOCALIZATION.md`](docs/LOCALIZATION.md).

---

## 💬 Community, Mods & Suggestions (`r/ShadowHeartsNocturne`)

Want to talk about **Shadow Hearts: Nocturne**, share your **mods or HD texture/FMV packs**, pitch **feature suggestions**, post ultrawide screenshots, find **Co-op partners**, or chat with other fans of the **Émigré Collection** (*Koudelka* & *Shadow Hearts* 1–3)?

- **Official Subreddit:** [**reddit.com/r/ShadowHeartsNocturne**](https://www.reddit.com/r/ShadowHeartsNocturne/) — The hub for community discussion, mod showcases, feature ideas, guides, and general feedback!
- **Found a Bug or Crash?** Click the **Bug icon** in the top-right bar of `Shadow Hearts Nocturne.exe` (next to the Reddit & GitHub buttons) to auto-generate a privacy-scrubbed diagnostic stat sheet + pre-filled [**GitHub Issue**](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/issues) in one click.

---

## 🏆 Credits, Notable Mentions & How to Get Featured

**Shadow Hearts: Nocturne** includes a full, scrollable **Credits & Notable Mentions** showcase directly inside the Launcher (**About & Links → Credits & Notable Mentions**) with live GitHub syncing, section filter pills, sorting (`Featured` / `A–Z` / `Newest`), clickable profile links, and **bespoke gothic crest badges & honor cards for every section**.

**Yes — you can appear in multiple sections!** If you help in more than one area (for example, you earn **Bug Hunter** on GitHub *and* publish a **Mod** *and* help newcomers on **Reddit**), you earn a badge card in **every** qualifying section plus a multi-section **`★2x` / `★3x`** star indicator.

### Section Hierarchy, Tier Ladder & Exact Qualification Rules

| Order | Section & Crest | Tier 1 (Single Ring) | Tier 2 (Single Ring) | Tier 3+ (Double-Ring Seal) | Auto or Curated? |
| :---: | :--- | :--- | :--- | :--- | :--- |
| **1** | **★ Creators** *(Pinned)* | **The NfgBro's — NfgOdin & NfgAnarchy** *(hardcoded & unmovable at the very top)* | — | — | Pinned in C++ |
| **2** | **♥ Supporters** | **Supporter** *(single flat voluntary thank-you — intentionally no dollar tiers; donations never buy perks)* | — | — | Manual opt-in |
| **3** | **◈ Testers & Bug Hunters** | **Playtester** (`1+` verified issue) | **Visual Scout** *(screenshot)* / **Clip Chronicler** *(video clip)* | **⚔ Bug Hunter** (`5+` verified) → **★ Elite Bug Hunter** (`15+` verified) | Auto via GitHub Action *(Review PR)* |
| **4** | **⚙ Mod & Pack Makers** | **Mod Apprentice** (`1` merged mod/pack PR) | **Mod Craftsman** (`3+` merged PRs or published pack) | **Master Modsmith** (`5+` merged PRs or major mod/HD pack) | Auto (PRs) + Curated |
| **5** | **✦ Translators & Artists** | **Scribe / Artist** (`1` merged lang/art PR) | **Senior Scribe / Illustrator** (`3+` merged PRs) | **Grand Archivist** (`5+` merged PRs or full language/art pack) | Auto (PRs) + Curated |
| **6** | **✧ Reddit & Community** | **Community Helper** *(Reddit)* / **Idea Architect** (`1+` shipped `enhancement` issue) | **Guide Chronicler** *(guides)* / **Feature Visionary** (`3+` shipped features) | **Nemeton Elder** *(subreddit pillar)* / **Grand Visionary** (`5+` shipped features) | Auto (Shipped Ideas) + Curated |
| **7** | **❖ Special Thanks & Open Source** | **Contributor** (`1` merged code/doc PR) | **Core Contributor** (`3+` merged PRs) | **Engine Architect** (`10+` merged PRs) + **★ GitHub Stargazers** collective card & open-source libraries | Auto (PRs) + Curated |

> **★ Stargazer Bonus Flair:** Every credited GitHub contributor who has also starred the repository automatically receives a gold **`★`** Stargazer flair on their Honor Card, alongside the collective **`★ GitHub Stargazers`** thank-you card in Special Thanks!

### Badge & Icon Legend (Quick Cheat Sheet)
- **Single-Ring Crest:** Tier 1 & Tier 2 earned community badges (`Playtester`, `Visual Scout`, `Clip Chronicler`, `Mod Apprentice`, `Mod Craftsman`, `Scribe`, `Artist`, `Community Helper`, `Contributor`).
- **Double-Ring Seal:** Prestigious Tier 3+ badges (`Bug Hunter`, `Elite Bug Hunter`, `Master Modsmith`, `Grand Archivist`, `Nemeton Elder`, `Engine Architect`), **Creators**, and **Supporters**.
- **Section Emblems:** `★` Creators / Elite Bug Hunter · `♥` Supporters · `◈` Playtesters / Scouts · `⚔` Bug Hunters (5+) · `⚙` Mod & Pack Makers · `✦` Translators & Artists · `✧` Reddit & Community Helpers · `❖` Contributors & Open Source.
- **`★2x` / `★3x` (next to name):** Multi-section contributor who earned badges in 2 or more categories.
- **`★` (before role):** **Stargazer Bonus Flair** — credited contributor who also starred the GitHub repository.

### Fair-Play Rules, Anti-Spam & Privacy Terms
1. **Zero Spam Farming:** Raw unlabeled issues, duplicates, `invalid`, `spam`, `wontfix`, `not_planned`, or low-effort/AI-generated issue spam are strictly excluded from Playtester & Bug Hunter counts.
2. **Maintainer Review Gate:** The automated weekly bot ([`scripts/sync_credits.py`](scripts/sync_credits.py) / [`.github/workflows/sync-credits.yml`](.github/workflows/sync-credits.yml)) always opens a **Review PR** against `nightly` — no automated name is ever published without maintainer approval.
3. **Manual Entries Protected:** All manual entries (Supporters, Reddit Helpers, custom role notes) are preserved untouched across every automated sync.
4. **Privacy & Opt-Out Anytime:** We only list public handles/nicknames (never real names or private PayPal emails without explicit opt-in). Missing a credit, earned a tier upgrade, helped on Reddit, or want a handle change/removal? Use the 1-click [**Credit / Notable Mention Request Form**](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/issues/new?template=credit_request.yml) (also built right into the Launcher's Credits tab as **✎ Request Credit ↗**).
5. **Voluntary Support Disclaimer:** Supporting via PayPal is a voluntary gift to help cover development time and Co-op relay server costs — it never buys software features, game content, or guaranteed placement.

---

## Credits & License

- Built on **MIT-licensed** static recompilation foundations (`psxrecomp` + customized `ps2-native-recomp`), **SDL2**, **wgpu-native**, **Direct2D / DirectWrite / D3D11**, **Lua 5.4**, **cgltf**, **stb_image**, and **LZ4**.
- *Koudelka*, *Shadow Hearts*, *Shadow Hearts: Covenant*, and *Shadow Hearts: From the New World* are trademarks of their respective copyright holders (Sacnoth / Nautilus / Aruze / Midway / XSEED). This project is an independent, clean-room technical preservation effort and contains **zero** copyrighted game assets.
- Released under the [MIT License](LICENSE).

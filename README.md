# Shadow Hearts: Nocturne

[![Windows CI](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/actions/workflows/ci.yml/badge.svg)](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/actions/workflows/ci.yml)
[![License: CC BY-NC-SA 4.0](https://img.shields.io/badge/License-CC%20BY--NC--SA%204.0-C8A45D)](LICENSE)

**NVIDIA RTX R&D branch (`NVIDIA-only`):** Experimental native D3D12, DXR 1.1, and NVIDIA Streamline/DLSS/NRD/RTXDI/RTXMU/Remix work lives here, separate from `nightly` and `main`. The rest of this README tracks `nightly`.

Native Windows builds of *Koudelka* (PS1) and *Shadow Hearts*, *Shadow Hearts: Covenant* and *Shadow Hearts: From the New World* (PS2), made from your own discs. Setup statically recompiles each game's executable into a `game.dll` on your PC, and our own PS1 and PS2 runtimes run it. It isn't a PCSX2 or DuckStation wrapper, and it isn't a decompilation: the original game logic stays as recompiled code.

It's beta software. All four games boot and have been played to the first battle (some further), but none has been signed off start to finish yet: 0 of 26 milestones in [PLAYABILITY.md](PLAYABILITY.md).

[Download the latest release](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/releases/latest) · [Nightly branch](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/nightly) · [r/ShadowHeartsNocturne](https://www.reddit.com/r/ShadowHeartsNocturne/) · [PlayPorted listing](https://playported.com/ports/2822-koudelka/)

## Bring your own discs

This repo and its releases contain no game code, BIOS files, disc images, textures, audio or saves. You supply your own dumps (`.iso`, `.chd`, `.cso`, or `.bin`/`.cue`; Koudelka needs raw `.bin`/`.cue` or `.chd`). No console BIOS is needed.

## Games

| Game | Discs | Regions | Notes |
|---|---|---|---|
| Koudelka | 4 | NTSC-U, PAL (50 Hz), NTSC-J | D3D11 renderer up to 8x, software renderer up to 4x. PAL/JP overlays are still in progress. |
| Shadow Hearts | 1 | NTSC-U, PAL, NTSC-J | Hor+ widescreen with 2D field alignment kept 1:1. |
| Shadow Hearts: Covenant | 2 | NTSC-U, PAL, NTSC-J | Automatic disc swap. Optional Director's Cut upgrade from your own JP discs. |
| Shadow Hearts: From the New World | 1 | NTSC-U, PAL, NTSC-J | Least playtested of the four. |

The maintainers only own NTSC-U discs, so PAL, Japanese and fan-translated playthroughs haven't been checked end to end. Exact serials are in the [player guide](docs/PLAYER_GUIDE.md).

Co-op, the mod engine, HD packs, PGXP, Seam Fill, HDR, 60 FPS, Arachnophobia Mode (blurs spider enemies, SH1 so far), cheats and the card game are off and hidden until you turn on **Experimental / Beta Features** (the Beta pill in the launcher, or the first row of `F1 -> Settings -> Graphics`).

## Requirements

- Windows 10 (1903 or later) or Windows 11, 64-bit. Linux, Steam Deck and handheld PCs aren't tested.
- 8 GB RAM (16 GB recommended) and a GPU that can do DirectX 11, DirectX 12 or Vulkan.
- About 6 to 12 GB per installed game, plus about 2 GB for the portable toolchain. An SSD helps.
- Nothing else to install. Setup downloads its own Clang, CMake, Ninja and Python into `tools\portable\`.

## Install

1. Download the zip and unzip it anywhere outside `C:\Program Files\`. Everything stays in that folder.
2. Run `Shadow Hearts Nocturne.exe`. The setup walkthrough opens on first run.
3. Click **Scan ROM Folder...** (or pick discs one by one), then **Install & Build Games**. The one-time build takes roughly 5 to 15 minutes per game.
4. Click **PLAY**.

To update, use **Updates** (the `↻` icon, bottom left of the launcher) and click **Quick Update**. Saves, memory cards, save states, settings, mods and your built `game.dll` files are kept. If an update changes the game module ABI, only the affected `game.dll` is rebuilt.

## Documentation

- [Player guide](docs/PLAYER_GUIDE.md): discs and serials, updating, Steam shortcuts, the Covenant Director's Cut upgrader, HD packs, mods, co-op, saves, controls, troubleshooting and folder layout.
- [Features and background](docs/FEATURES.md): what each game gets, how Nocturne compares to emulators and real hardware, how the engine is put together, and how the project started.
- [Changelog](CHANGELOG.md): what changed since v1.0.0.
- [Playability tracker](PLAYABILITY.md)
- [Modding guide](docs/MODDING_GUIDE.md), [localization](docs/LOCALIZATION.md), and PS2 engine notes in [SHADOW_HEARTS_COVENANT.md](SHADOW_HEARTS_COVENANT.md).

## Reporting bugs

In game, open `F1` and pick **Capture Bug Snapshot**. It saves a screenshot and a report to `bug_reports\`, copies the report to your clipboard, and gives you buttons to open the folder or the GitHub bug form. In the launcher, the bug icon at the top right does the same for crashes and setup problems. Both scrub your Windows username and local paths, and neither touches game files or saves. For co-op problems, press `F10` in game and attach `%TEMP%\nocturne_coop_live.txt`.

Ideas, mods and screenshots go on [r/ShadowHeartsNocturne](https://www.reddit.com/r/ShadowHeartsNocturne/). Bugs go in [GitHub Issues](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/issues).

## Building from source

You need Clang (`llvm-mingw`) with C++20, CMake 3.20+ and Ninja. `scripts/portable.ps1` fetches all of them. MSVC and GCC don't work because the VU code uses Clang vector builtins. No game discs are needed to build the engine or run the tests.

```powershell
. .\tools\portable\env.ps1
cmake -S . -B build/engine -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++ `
  -DPS2_WGPU_DIR="$PWD/third_party/wgpu-native" -DCMAKE_PREFIX_PATH="$PWD/third_party/sdl2"
ninja -j 1 -C build/engine nocturne_launcher nfg_ps2 nfg_psx nfg_texconv
powershell -ExecutionPolicy Bypass -File scripts/verify_all.ps1
```

`verify_all.ps1` is the pre-commit gate: CI parity, the strict 10-language check, the C++ tests and the Python tests. Add `-IncludeStress` to also run the two long GS stress tests. CI runs everything except those two on every push to `main` and `nightly`.

## Credits and license

- Original NFG work (`NFG-PSXRecomp`, `NFG-PSXRuntime`, `NFG-HWGS`, the launcher, host, co-op, mod engine, tools, scripts and assets) is licensed under [CC BY-NC-SA 4.0](LICENSE), Copyright (c) 2026 NfgOdin, NfgAnarchy. The NFG Software Addendum at the end of the license adds a patent grant and spells out how the license applies to code: free to use, share and change, never to be sold.
- The PS2 recompiler and runtime come from [`exoteric33/ps2-native-recomp`](https://github.com/exoteric33/ps2-native-recomp) (`eerecomp`, `vurecomp`, `chdunpack`, `ps2runtime`) and stay under the [MIT License](LICENSE-MIT-UPSTREAM.txt), Copyright (c) 2026 Samir Nuri, exoteric33. The PS1 recompiler and runtime were written from scratch in this repo.
- Also used: SDL2, wgpu-native, Direct2D / DirectWrite / D3D11, Lua 5.4, cgltf, stb_image, LZ4 and [rcheevos](https://github.com/RetroAchievements/rcheevos) (MIT, see [`third_party/rcheevos/LICENSE`](third_party/rcheevos/LICENSE)).
- We use AI coding tools alongside our own work. All of the code is here to read.
- The launcher ships no AI artwork and no retail art; game tiles and tarot cards are drawn in code. The only AI-generated media are the three Soul Tarot result sounds in `assets/cards/music/`, made by NfgOdin with Suno on a paid Pro plan that allows redistribution (see [`README.txt`](assets/cards/music/README.txt) there).
- *Koudelka*, *Shadow Hearts*, *Shadow Hearts: Covenant* and *Shadow Hearts: From the New World* are trademarks of their respective owners (Sacnoth / Nautilus / Aruze / Midway / XSEED). This is an independent project and contains no game assets.
- Contributors, testers and translators are listed in the launcher's Notable Mentions. How that works: [docs/CREDITS.md](docs/CREDITS.md).
- An optional [PayPal tip jar](https://www.paypal.com/donate/?hosted_button_id=JDKMLHCTTYAGE) helps cover relay hosting and dev time. It doesn't buy builds, features or perks.

### Why CC BY-NC-SA 4.0

Nocturne started out under MIT, same as the upstream recompiler. We switched our own work to CC BY-NC-SA 4.0 so it stays free for the community. Nobody gets to take what we built, put it behind a paywall, a Patreon tier or a store page, and sell it back to the people it was made for.

What that means in practice:

- **Free to use, share and change.** Fork it, mod it, port it, learn from it.
- **No selling it.** You can't use NFG code, tools or assets commercially. That includes paid builds, paid early access and bundling it into something you charge for.
- **Changes stay open.** If you share a modified version, it has to carry the same license, so it stays free too.
- **Credit the people who made it.** Keep the NfgOdin and NfgAnarchy credit and the upstream MIT notices, link the license, and say what you changed.

Some parts don't fall under this. The upstream pieces from `exoteric33/ps2-native-recomp` (`eerecomp`, `vurecomp`, `chdunpack` and the `ps2runtime` core) are still MIT, as their authors released them, and that license allows commercial use. Third-party libraries in `third_party/` keep their own licenses.

Nocturne will never charge for builds, features or perks. The tip jar is optional and buys nothing.

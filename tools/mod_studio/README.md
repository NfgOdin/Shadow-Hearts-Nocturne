# Shadow Hearts: Nocturne — Mod Studio (Beta)

> **Active Beta Tooling:** Nocturne Mod Studio is a free, open-source developer workbench for creating gameplay mods, cheat packs, and converted HD texture packs across the **Shadow Hearts: Nocturne — Émigré Collection** (*Koudelka*, *Shadow Hearts*, *Shadow Hearts: Covenant*, *Shadow Hearts: From the New World*).
> Dedicated development branch: [`mod-studio`](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/mod-studio) · Community discussion & mod showcases: [**r/ShadowHeartsNocturne**](https://www.reddit.com/r/ShadowHeartsNocturne/)

## Quick Start

1. Double-click **`Launch Mod Studio.cmd`** in your Nocturne root folder (uses the bundled portable Python automatically — no system Python install required).
2. Or launch directly from the command line:
   ```powershell
   .\tools\portable\python\python.exe scripts\nocturne_mod_studio.py --install-dir . --game sh2-covenant
   ```
3. Works on **any Windows 10/11 PC** (AMD, Intel, NVIDIA, desktops, laptops, handhelds — zero vendor-specific dependencies).

## 8-Tab Workbench Overview

| Tab | Purpose |
|---|---|
| **1. Rules & Presets** | Visual no-code rule builder for HP/MP/Cash/Ring hooks and starter presets across all 4 games. |
| **2. Lua IDE & Settings** | Embedded **Lua 5.4** script editor with syntax validation, semantic API snippets, and configurable `mod.json` settings UI. |
| **3. Memory Patches (`.pnach`)** | Structured Layer 2 `.pnach` table editor for mod-bundled memory patches. |
| **4. Assets & Layers** | Scaffolds all 4 mod layers (`files/`, `textures/`, `video/`, `models/`, `patches/`, `scripts/`, `plugins/`) and exports `.nocturne-mod` `.zip` archives. |
| **5. RAM Map & C++ SDK** | Verified Émigré Collection RAM address reference plus 1-click Layer 4 C-API (`NocturneModApiV1`) `.dll` plugin scaffold generator. |
| **6. Conflicts & Dev Tools** | Cross-mod conflict scanner and `--mod-dev` launcher (`F9` hot-reload, `F10` Live Modder Inspector). |
| **7. Cheats Studio** | Drop-in PS2 `.pnach` (`[Sections]`, `00/10/20/30/40/60/D0/D1/E0/E1`) & PS1 *Koudelka* GameShark `.txt`/`.cht` (`30/80/50/D0-D3/E0-E3`) editor, opcode validator, static `.text` code-patch detector, and direct saver to `games/<slug>/cheats/`. |
| **8. PCSX2 `.DDS` Converter** | Frontend for `scripts/pcsx2_pack_convert.py` + native multi-threaded `engine/nocturne_texconv.exe` to convert PCSX2 `.dds`/`.png` HD texture packs (RGBA8/BGRA8 + BC1–BC7) into Nocturne hash format inside `games/<slug>/texture_packs/`. |

## Architecture (In-Repo Modular Layout)

- `scripts/nocturne_mod_studio.py` — Zero-dependency stdlib HTTP server + embedded web app UI (`Launch Mod Studio.cmd` entry point).
- `tools/mod_studio/cheats_helper.py` — PS2 `.pnach` & PS1 GameShark `.txt` validator/scanner matching `host/cheat_engine.hpp`.
- `tools/mod_studio/pack_helper.py` — Bridge to `scripts/pcsx2_pack_convert.py` & `engine/nocturne_texconv.exe`.
- `docs/MODDING_GUIDE.md` — Full 4-layer Mod Engine & Lua 5.4 API reference.

## Running Tests

```powershell
.\tools\portable\python\python.exe tests\mod_studio_test.py
.\tools\portable\python\python.exe tests\texconv_test.py --texconv engine\nocturne_texconv.exe
.\build\engine\mod_engine_test.exe
```

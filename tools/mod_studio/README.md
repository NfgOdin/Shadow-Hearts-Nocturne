# Nocturne Mod Studio (Beta)

We made Mod Studio because we want people modding *Koudelka* and the *Shadow Hearts* games, and making a quality-of-life tweak, a rebalance or a texture pack shouldn't mean setting up a C++ compiler or a hex editor.

It's early. Mod Studio, the mod engine, `.glb` model swaps and the C++ SDK pass our automated tests and run our small starter mods (`NemetonLantern`, `NocturneDurabilityMod`, `NFG-ModelOverhauls`), but nobody has built a big mod with them yet. Expect rough edges, report what breaks, and tell us which hooks or tools you actually need. Mods and showcases go on [r/ShadowHeartsNocturne](https://www.reddit.com/r/ShadowHeartsNocturne/).

## What you can and can't mod

Nocturne runs a recompiled copy of each game's own code, not a rewrite, so some things are easy and some aren't.

- Files and assets: HD textures (PCSX2 `.dds`/`.png` packs can be converted with `engine/nfg_texconv.exe`), HD cutscenes, voice and audio swaps such as an UnDub, UI and font edits, replacing any disc file, and `.glb` character swaps (experimental, Koudelka on D3D11 only).
- `.pnach` and GameShark patches: memory, balance, difficulty, camera and gameplay changes.
- Lua 5.4 scripts: HUD overlays, item, durability and stat trackers, challenge rules, randomizers, Judgment Ring tweaks, and settings that show up in the launcher and the `F1` mods menu.
- Native C++ plugins (opt-in): read and write game memory, with 6 callbacks (`on_boot`, `on_frame`, `on_battle_start`, `on_turn_begin`, `on_ring_result`, `on_area_load`) from `sdk/nocturne_mod_api.h`. API v2 plugins can also hold the controller for a few seconds at a time and, on Koudelka, ask for small pictures of the game.

What isn't realistic yet: total conversions, or new dungeons and new boss AI. The game scripts, collision and enemy AI are still in the original developers' binary formats.

## Starting it

Run `Launch Mod Studio.cmd` in your Nocturne folder. It uses the bundled portable Python, so you don't need Python installed. From a terminal:

```powershell
.\tools\portable\python\python.exe scripts\nocturne_mod_studio.py --install-dir . --game sh2-covenant
```

It runs on Windows 10 and 11, 64-bit, on any GPU.

## The tabs

| Tab | What it's for |
|---|---|
| Rules & Presets | Build simple rules (HP, MP, money, ring) without code, and start from presets for all 4 games. |
| Lua IDE & Settings | A Lua 5.4 editor with syntax checks and API snippets, plus the settings your mod shows in `mod.json`. |
| Memory Patches (.pnach) | A table editor for the `.pnach` patches your mod ships. |
| Assets & Layers | Sets up the mod folders (`files/`, `textures/`, `video/`, `models/`, `patches/`, `scripts/`, `plugins/`) and exports a `.nocturne-mod` zip. |
| RAM Map & C++ SDK | Known memory addresses for each game, and a generator for a C++ plugin skeleton (`NocturneModApiV1`). |
| Conflicts & Dev Tools | Finds mods that touch the same things, and starts the game with `--mod-dev` (`F9` reloads, `F10` opens the mod inspector). |
| Cheats Studio | Edits PS2 `.pnach` and Koudelka GameShark `.txt`/`.cht` cheats, checks the codes, warns about code patches, and saves to `games/<slug>/cheats/`. |
| PCSX2 .DDS Converter | Converts PCSX2 `.dds`/`.png` texture packs (RGBA8, BGRA8, BC1 to BC7) into Nocturne's format in `games/<slug>/texture_packs/`, using `scripts/pcsx2_pack_convert.py` and `engine/nfg_texconv.exe`. |

## Where the code is

- `scripts/nocturne_mod_studio.py`: a small HTTP server and the web UI it serves. `Launch Mod Studio.cmd` starts it.
- `tools/mod_studio/cheats_helper.py`: checks `.pnach` and GameShark codes the same way `host/cheat_engine.hpp` does.
- `tools/mod_studio/pack_helper.py`: calls `scripts/pcsx2_pack_convert.py` and `engine/nfg_texconv.exe`.
- The full mod engine and Lua API reference is in [docs/MODDING_GUIDE.md](../../docs/MODDING_GUIDE.md).

## Tests

```powershell
.\tools\portable\python\python.exe tests\mod_studio_test.py
.\tools\portable\python\python.exe tests\texconv_test.py --texconv engine\nfg_texconv.exe
.\build\engine\mod_engine_test.exe
```

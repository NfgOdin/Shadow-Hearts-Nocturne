# Features and Background

What each game gets, how Nocturne compares to emulators and real hardware, how it's put together, and how the project started. Everything here is beta: see [PLAYABILITY.md](../PLAYABILITY.md) for how far each game has actually been tested.

## The games

All four games output a steady 60 Hz (50 Hz for PS2 PAL discs, which `--ntsc` overrides). *Shadow Hearts* runs at 60 FPS like the original. *Covenant* and *From the New World* keep their original 30 FPS gameplay unless you turn on the Beta 60 FPS option, which Koudelka doesn't have. Every game has turbo: hold `Tab`, press `F3`, or press `L3` on a controller.

**Koudelka** (1898). PS1, 4 discs, `games\koudelka\game.dll`. Our own R3000A and GTE recompiler and runtime (`NFG-PSXRecomp`, `NFG-PSXRuntime`). A D3D11 renderer from 1x to 8x and a software renderer from 1x to 4x, 16x anisotropic filtering and a sharp 3D filter, PAL timing that switches on by itself, SPU audio that follows the hardware docs (Gaussian interpolation and the game's own reverb), RetroAchievements (casual, Beta), card drops and NPC card duels, save states, and automatic disc swaps. Beta extras: PGXP, Seam Fill for upscaled models, HDR with automatic peak and paper white, GPU texture dumping, `.glb` model swaps, and online or LAN co-op (tested with 2 players; 3 players untested). Five visual presets combine FXAA, bloom, vignette, AMD CAS, AMD FSR 1.0 and 24-bit de-dithering.

**Shadow Hearts** (1913). PS2, 1 disc, `games\sh1\game.dll`. Hor+ widescreen (16:10, 16:9, 21:9, 32:9 or Auto) that keeps the pre-rendered 2D backgrounds lined up 1:1, forced bilinear and 16x filtering on 3D, a low-latency input path for the Judgment Ring, RetroAchievements (casual, Beta), area autosave and compressed save states, an offline extractor for textures (about 1,000 PNGs) and the 19 cutscenes, and a one-click VU1 baker. Co-op for up to 4 is in the code but untested.

**Shadow Hearts: Covenant** (1915). PS2, 2 discs, `games\sh2-covenant\game.dll`. Overlays found at runtime, automatic disc swap with shared files stored once, and the Director's Cut upgrade (English dub or UnDub, switchable). Hor+ widescreen with the HUD kept in a 4:3 area if you want, Beta 60 FPS, a live Judgment Ring HUD and a strict ring mode, RetroAchievements (casual, Beta), area autosave and compressed save states, and the offline extractor (about 5,650 PNGs and 40 cutscenes). Co-op for up to 4 is untested.

**Shadow Hearts: From the New World** (1929). PS2, 1 disc, `games\sh3-ftnw\game.dll`. The same widescreen and HUD options, Beta 60 FPS, the ring HUD and strict mode, RetroAchievements support (RetroAchievements has no set for this game yet), autosave and save states, the offline extractor, a 1x to 12x scale slider, and depth-based post effects. Co-op for up to 4 is untested.

Exact serials and regions are in the [player guide](PLAYER_GUIDE.md#discs).

## How it works

```mermaid
flowchart LR
    L["Shadow Hearts Nocturne.exe<br/>(launcher)"]
    PS1["engine/nfg_psx.exe<br/>(PS1 runtime, D3D11)"]
    PS2["engine/nfg_ps2.exe<br/>(PS2 runtime, wgpu)"]
    K["games/koudelka/game.dll"]
    S1["games/sh1/game.dll"]
    S2["games/sh2-covenant/game.dll"]
    S3["games/sh3-ftnw/game.dll"]

    L --> PS1
    L --> PS2
    PS1 --> K
    PS2 --> S1
    PS2 --> S2
    PS2 --> S3
```

The engine is shared and the games aren't. Each game gets unpacked from your discs and recompiled into its own `game.dll`, once, on your PC. The two engine programs load those modules.

That split keeps updates small. Quick Update only downloads the engine files (`Shadow Hearts Nocturne.exe`, `engine\nfg_ps2.exe`, `engine\nfg_psx.exe`, `engine\nfg_texconv.exe`, and the AI Player bridge and program), checks their SHA-256, updates the bundled mods without touching your `settings.json`, and restarts. Your games aren't rebuilt.

The exception is when the engine and the game modules have to agree on something new. Every `game.dll` carries an ABI version and a fingerprint of the structures it shares with the engine. If an update changes either (the PS2 ABI v2 change for ultrawide was one), the updater notices and rebuilds only the modules that need it. Saves, settings, mods and unpacked discs stay put.

## Compared to emulators and a real console

People fairly ask why they'd use this instead of PCSX2, DuckStation or the real thing. Here's where each one stands today.

| | Nocturne (`nightly`) | Emulators (PCSX2, DuckStation) | PS1/PS2 on a CRT |
|---|---|---|---|
| Tested playthroughs | Beta. 0 of 26 milestones in [PLAYABILITY.md](../PLAYABILITY.md) signed off; all 4 games played to the first battle | 15 to 20+ years of full playthroughs. Better. | The reference. Better. |
| Setup and disk space | A 5 to 15 minute build per game and 6 to 12 GB unpacked per game. No BIOS needed. | Boots an `.iso` or `.chd` right away. Better. Needs a BIOS dump. | Put the disc in. Slow loads. |
| Input lag and ring timing | 60 Hz pacing, 250 Hz pad polling, tearing allowed when VSync is off | Low on DuckStation with run-ahead; PCSX2 adds a little buffering | No lag at all. Better. |
| High resolution and MSAA | Koudelka 1x to 8x. The main PS2 renderer is a compute shader (`gs.wgsl`); the hardware path (`hwdraw`) is 1x and experimental | Mature hardware renderers with MSAA. Better for PS2. | 240p/480i |
| Online or LAN co-op | Built in. Tested with 2 players on Koudelka; PS2 untested. Better. | No turn-based co-op built in | Pass the controller |
| Mods and the Director's Cut | 4-layer mod engine (files, `.pnach`, Lua, C++), Mod Studio, Koudelka `.glb` swaps, switchable Director's Cut. Better. | Texture packs, `.pnach` and GameShark cheats | Stock discs |
| Platforms | Windows 10/11 64-bit only | Windows, Linux, Steam Deck, macOS, Android. Better. | The console |

What you get here that emulators don't have: no BIOS dump, co-op, Koudelka model swaps, the mod engine and Mod Studio, the Covenant Director's Cut with a dub/UnDub switch, a launcher in 10 languages, the Judgment Ring dojo, a PDF and CBZ library, the memory card suite, Hor+ widescreen with HUD anchoring, PS2 post effects, the Beta hardware PS2 renderer (NFG-HWGS, 1x, 2x or 4x MSAA), the `F10` profiler, and one-click bug snapshots.

What emulators do better: they've been tested through every dungeon and late-game edge case for decades, and we haven't. They boot compressed images instantly with no build step and no 6 to 12 GB unpack. PCSX2's hardware renderer with MSAA is faster at 4K and 8K than our compute shader, because our own hardware renderer (NFG-HWGS) is still Beta and hands some effects back to the compute shader. And they run on Linux, Steam Deck, macOS and Android, with RetroAchievements, BC7 texture packs, and DuckStation's PGXP database, run-ahead and PS1 MSAA.

What real hardware does better: it's accurate by definition, with no recompilation edge cases and no driver quirks. A CRT has no display lag. And there's no antivirus, toolchain or Windows settings to deal with.

## Feature details

### Launcher

- The launcher is a timeline of the four games (Koudelka 1898, Shadow Hearts 1913, Covenant 1915, From the New World 1929), each with its own colors and page. It works with mouse, keyboard or a controller. Each game page shows trophies, saves and playtime, and has a cover art picker (`.png`, `.jpg` or `.webp`, with a backup of the old one, a switch between your image and the drawn crest, and a reset). It remembers its window size, and it uses less power when it isn't focused.
- The UI comes in 10 languages: English, Spanish, Italian, French, German, Brazilian Portuguese, Japanese, Russian, Korean and Simplified Chinese. Switch with the flag button in the title bar; the `F1` menu, in-game messages, trophy pop-ups and Soul Tarot follow. Card and character names stay as the games spell them, and mod descriptions stay as their authors wrote them. To fix or add a language, see [LOCALIZATION.md](LOCALIZATION.md).
- The library shelves your own PDFs and CBZs (manga, guides, novels, anything) from `library\`, plus manuals on each game's page, with a built-in reader.
- Soul Tarot (Beta) has 602 cards: 69 from Koudelka, 150 from SH1, 235 from Covenant and 148 from FTNW, covering the main cast, NPCs, monsters and bosses, plus 12 crest spells. The art is drawn in code by default, and card art packs can replace it. There's a card viewer, a 20-card Judgment Ring duel in the launcher, NPC duels in game (`Square`), and cards that drop from battles and trophies in all four games.
- **Updates** (the `↻` icon) switches between Stable, Nightly and Dev, and with Beta on and an NVIDIA RTX card it can build the NFG-RTX special build. **Settings** (the gear next to the language flag) has each game's options, and **Settings -> Advanced & Maintenance** has disc health and repair tools. **Mods & Packs** (shown with Beta on) has HD packs, the mod catalog, texture extraction and upscaling, the Director's Cut audio switch, save bundle export and a screenshot viewer.

### Koudelka

- The D3D11 renderer goes from 1x to 8x, recovers from a lost device, and has nearest, bilinear and sharp bilinear filtering for 3D. VSync off really is off. PGXP keeps vertex positions below a pixel and corrects textures for perspective, which removes most of the PS1 wobble. Seam Fill is always on with it, to cover the small gaps in character models. In the software renderer and at 1x, where Seam Fill doesn't draw, small polygons (6 native pixels or less) keep whole-pixel corners so faces stay closed, and they still wobble.
- **F1 -> Settings -> Graphics** and **Post-FX** have FXAA, AMD FSR 1.0, AMD CAS, bloom, vignette, 24-bit de-dithering, scanlines, and five presets (Raw PS1, Gothic Noir, Crisp Classic, Vibrant HD, Candlelight).
- Model swaps (Beta) take a glTF 2.0 `.glb` with up to 96 bones and drive it from the game's 16-bone skeleton. They use the game's camera and room lighting, find Koudelka, Edward and James by their palettes even in battles, and draw battle weapons at the right depth. Koudelka only, D3D11 only, safe in co-op.
- More Beta options: GPU Thread draws on a second CPU core for a much faster Turbo, Background Upscaling smooths the painted rooms above 1x, Save Point Hint tells you which button saves in a save room, Examine Hint shows when the spot you face can be examined, Item Descriptions shows what the highlighted item does right in the item list, read from your disc, Quick Map opens the map with a press of R3 while you walk, Take From Party lets you equip an item another character has on, and Subtitles shows your own `.srt` files in cutscenes and movies. Make English Subtitles writes such files from the voices on your own discs, on your PC.
- Hats (Beta): Koudelka, Edward and James can each wear a hat in rooms, scenes and battles. Six come with Nocturne (Santa, Elf, Reindeer Antlers, Witch, Top Hat, Crown) and you can add your own `.glb` models. Pick them in the launcher or under `F1`.
- The SPU runs at its native 44.1 kHz with the hardware Gaussian interpolation, pitch modulation, the noise generator, and the reverb unit driven by the game's own presets. XA voice survives co-op checkpoints. Time-stretching is there for frame drops. There are 50 trophies and 10 save state slots, a Rewind Hotkey (hold it to step back up to 20 seconds), the memory card is written safely in the background, and disc swaps happen on their own.

### Shadow Hearts, Covenant and From the New World

- Output is a steady 60 Hz (50 Hz on PAL, `--ntsc` overrides) with a short present queue and 250 Hz controller polling, so the ring feels right. Turbo goes from 1.5x to max.
- Widescreen offers Auto, 4:3, 16:10, 16:9, 21:9, 32:9 and Stretch. It widens the 3D camera properly instead of stretching, and it turns on by itself when you leave 4:3. The HUD and ring can stay in a 4:3 area (off, ultrawide only, or all widescreen). SH1's pre-rendered backgrounds stay lined up 1:1.
- The launcher's scale slider goes from 1x to 12x, and `F1` allows custom scales. Tile binning runs on the GPU, and battles can drop the scale a step when they get heavy.
- **F1 -> Settings -> Post-FX** has SSAO, HDR bloom, SSGI light bounce, filmic tone mapping, vignette, AMD FSR 1.0 (off, quality, ultra), AMD CAS, FXAA (off, fast, quality), color temperature, film grain, CRT masks, 2D text sharpness and mipmap bias. Photo mode is on `F4`.

### Covenant Director's Cut (Beta)

The upgrade uses your own Japanese *Shadow Hearts II: Director's Cut* discs. The Director's Cut files get packed into `games\sh2-covenant\dc_pack\` and mounted over your untouched US install at boot. `game.dll` knows the `FIELD.BIN` checksums for both versions, so switching doesn't need a rebuild. Setup builds both the English dub and the UnDub (Japanese voices, English text), and one click switches between them. Old v1.1 installs get migrated. If you own the Japanese Director's Cut, Setup can also install it on its own.

It adds 155 Director's Cut files (Nahash Temple, Sea of Woods, Deeper Neam Ruins, Dog Shrine, the Ring Soul quizzes, the DC opening, disc 2's `N125.LSD` with US subtitles grafted in, and the 11th "Beautiful Fool" costume), hooks up the dungeon entrances in the US game, and translates the Director's Cut scripts on your PC. Translations are cached locally, optional packs can go in `assets/dc_translations/`, and there's an offline fallback that cleans the text to plain ASCII. Steps are in the [player guide](PLAYER_GUIDE.md#covenant-directors-cut-upgrade-beta).

### Co-op (Beta)

Koudelka supports up to 3 players and has been played live with 2. It's good enough for real sessions, with some rough edges, and the 3-player mode hasn't been tried. The PS2 games support up to 4 players in code, and none of that has been tested live.

- Whoever has control plays with no added input lag, which matters for the ring. On Koudelka the other players follow frame by frame, so damage rolls, crits, misses and enemy groups match on every screen.
- On Koudelka, control passes on its own at each character's battle turn (Koudelka, Edward, James) and for level-up points. Battles, cutscenes, FMVs and room changes stay in sync. SH2 and SH3 have hooks for ring callouts and relay combos (untested); SH1 uses `F6` to pass control by hand.
- State is compressed in the background so handoffs don't stutter. Sending is paced (about 48 to 52 KB in flight, around 6 Mbps direct or 3.4 Mbps through the relay) so home routers don't choke. It tries a direct connection first and falls back to the public relay at `137.131.24.235:47191`, or your own (`tools/nfg_coop_relay/coop_relay.py`). There are retries, a watchdog that nudges a silent player after 2.5 seconds, and the host's double-tap `F6` to take control back.
- Co-op campaigns save to `games\<slug>\coop_saves\<campaign>\`, apart from solo saves. RetroAchievements is off during co-op.
- `F10` cycles the overlay (off, compact, full): FPS, CPU and RAM, a frame time graph, and GPU, audio and co-op status. It updates 5 times a second and pauses while `F1` is open. While it's on, it writes co-op telemetry to `%TEMP%\nocturne_coop_live.txt` once a second and deletes the file when you turn it off.

### Mods (Beta)

The four layers are covered in the [player guide](PLAYER_GUIDE.md#mods-beta) and the [modding guide](MODDING_GUIDE.md). The catalog (`assets/mods/catalog.json`) has 4 official mods, plus one on the Nightly channel only:

- `NFG-ModelOverhauls` (2.0.0): for swapping in your own `.glb` for Koudelka, Edward or James (off by default).
- `NemetonLantern` (Nocturne Item Glow Mod 1.2.4, WIP): makes pickups glow. `*` toggles it. Koudelka. It stays off in battles and scripted scenes. Some small room objects that aren't items may still glow.
- `NocturneDurabilityMod` (1.2.2): shows weapon durability and warns when it's low, plus weapon skill and spell levels with progress to the next level. The main menu shows them all; elsewhere a gauge fades in for a few seconds when a value changes. `8` toggles it. Koudelka.
- `Judgment Ring Assist` (`trilogy_judgment_ring_assist` 1.0.0): optional timing help for the ring in all three PS2 games.
- `NFG-AIPlayer` (AI Player Bridge 0.1.0, Beta, nightly only): lets the AI Player program in `tools\ai_player` watch Koudelka and hold controller 1, for auto-battles and a chess-style battle board. Its plugin comes from the nightly download, not the repo. Needs `allow_native_plugins = 1`; achievements pause while it is on.

`assets/mods/` also has some experimental and older mods you can import by hand: `DirectorsCutWarpQA`, `NemetonTracker`, `ChronicleUnleashed`, `CrimsonFlow`, `EclipseChallenge`, `PartyVitalsHUD` and `NocturneQoL`.

Mod Studio (`Launch Mod Studio.cmd`) is a separate desktop tool with 8 tabs: rules and presets, a Lua editor, `.pnach` patches, assets and layers, a RAM map and the C++ SDK, conflict checks, cheats, and a PCSX2 `.dds` converter. With `--mod-dev`, mods reload on their own, `F9` reloads by hand and `F10` opens the mod inspector. It exports `.nocturne-mod` files. See [its README](../tools/mod_studio/README.md).

### Ring dojo, menus, achievements and screenshots

- The Ring Dojo in the launcher has 6 practice modes: Standard, Tight, Blind, Fake, Gamble and Relay Combo. In game, Covenant and From the New World have a live ring HUD and a strict ring challenge.
- The `F1` menu (or `Start+Select`, or `Guide`) works the same on PS1 and PS2: graphics, audio (master, BGM, SFX, chimes, output device, time-stretch), controls and co-op, mods, a save state browser with thumbnails, photo mode and the RetroAchievements list. On Koudelka the menu buttons don't reach the game, so `Start+Select` doesn't soft-reset it.
- Achievements come from [RetroAchievements](https://retroachievements.org), in casual mode only (Beta, off in co-op). Log in once on the launcher's RetroAchievements page; the password goes to RetroAchievements and only the login token is kept, encrypted on your PC. Koudelka, Shadow Hearts and Covenant have sets; From the New World has none yet. Unlocks pop up in game with a chime and a screenshot, and the launcher shows your list with RetroAchievements' badges and points. If one doesn't unlock the way it should, report it on our GitHub, not to RetroAchievements: their set makers can't fix problems in this port.
- **Button Icons** (Beta) shows Xbox, PlayStation, Nintendo or generic buttons in our in-game menus, depending on the controller you use.
- Every game has 10 save state slots, and **Undo Last Load** in the `F1` menu puts the game back as it was before a load. `F12` saves a PNG of just the game to `games\<slug>\screenshots\`.

## Background

### How it started

This began as a learning project on one PC, put on GitHub so two brothers (NfgOdin and NfgAnarchy, the NFG Bros) could pass code back and forth. People got interested a lot faster than we expected. We tagged v1.0.0 early because all four games booted and ran, not because anyone had finished them. That was on us.

So everything here is still beta and needs real playthroughs and stress testing. We're making it for the people who already love *Koudelka* and *Shadow Hearts*, and we'd like it to be a good open home for PC playthroughs, mods and texture packs. Bug reports (**F1 -> Capture Bug Snapshot**), playthrough notes and contributions all help.

### What it is and isn't

- It isn't a PCSX2 or DuckStation wrapper. The recompilers and runtimes are all C++20 in this repo (our code under CC BY-NC-SA 4.0, the upstream PS2 code under MIT; see [credits and license](../README.md#credits-and-license)). Your discs get recompiled into a native 64-bit Windows `game.dll` on your PC. Where PCSX2 or DuckStation come up elsewhere, it's only about importing your memory cards or texture packs from them.
- It isn't a decompilation like *Ship of Harkinian*. The original game logic (battle math, AI, event scripts) stays as recompiled code in `game.dll`. Around it we put our own runtimes, modern graphics and audio, and hooks for things like widescreen, 16x filtering, file overrides, model swaps, co-op, trophies and mods.
- No game files, BIOS dumps, disc images, retail textures, audio, scripts or prebuilt `game.dll` files are stored or shared here.

### Who wrote what

- The PS1 side (`NFG-PSXRecomp` in [`recomp/nfg_psxrecomp/`](../recomp/nfg_psxrecomp/) and `NFG-PSXRuntime` in [`nfg_psxruntime/`](../nfg_psxruntime/)) was written from scratch in this repo. It isn't based on `RetroPortingToolKit/psxrecomp` or any other PS1 recompiler. The only outside code is the `cgltf` and `stb_image` headers (MIT/public domain), used for model swaps.
- The PS2 side builds on the MIT-licensed [`exoteric33/ps2-native-recomp`](https://github.com/exoteric33/ps2-native-recomp) (`eerecomp`, `vurecomp`, `chdunpack` and the PS2 [`runtime/`](../runtime/)). We extended it a lot for these games: runtime overlay loading, widescreen and HUD anchoring, 2D background alignment, deinterlacing, 16x filtering, post effects, PAL timing and disc swapping.
- Everything else is ours: the launcher, setup and updater, the shared `F1` menu, the 10-language UI, the bug reporter, co-op and its relay ([`tools/nfg_coop_relay/`](../tools/nfg_coop_relay/)), the mod engine, SDK and Mod Studio, the texture converter ([`tools/nfg_texconv.cpp`](../tools/nfg_texconv.cpp)), the memory card suite ([`launcher/nfg_memcard_suite.cpp`](../launcher/nfg_memcard_suite.cpp)) and the Director's Cut upgrader.
- We use AI coding tools alongside our own work, mostly for the hardware, shader and Win32 parts. All of it is here to read.

### Why the NFG names

Early builds used generic names like `psxrecomp` and `engine\nocturne_*.exe`. People mixed our code up with other projects, and it wasn't clear where the upstream code ended and ours began. So:

1. The PS1 recompiler and runtime are now `NFG-PSXRecomp` and `NFG-PSXRuntime`, so nobody thinks they're a fork of `RetroPortingToolKit/psxrecomp`.
2. The upstream PS2 parts (`eerecomp`, `vurecomp`, `chdunpack`, `ps2runtime`, and the PS2 Disc Toolkit in [`tools/nfg_disc_toolkit/`](../tools/nfg_disc_toolkit/)) keep their names and their MIT credit. Our programs and tools carry the NFG name (`engine\nfg_psx.exe`, `engine\nfg_ps2.exe`, NFG TexConv, NFG TurnSync, NFG Memory Card Suite).
3. Those tools are written to work beyond these four games.
4. Existing players didn't lose anything. Quick Update renames the old `engine\nocturne_*.exe` files, and the `game.dll` export names didn't change, so PS2 games didn't need a rebuild. Koudelka's PGXP change raised its ABI to 4 (`kPsxGameAbiVersion`), which triggers one automatic rebuild of `koudelka\game.dll` with saves, states, settings and mods kept.

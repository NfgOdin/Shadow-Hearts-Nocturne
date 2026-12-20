# Player Guide

Everything past the basic install: discs, updates, shortcuts, the Director's Cut upgrade, packs, mods, co-op, saves, controls, and fixes for common problems. The short install steps are in the [README](../README.md).

## Installing

1. Download [`Nocturne-main-v1.0.0-Win.zip`](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/releases/download/v1.0.0/Nocturne-main-v1.0.0-Win.zip) (or pick one from [Releases](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/releases)) and unzip it somewhere outside `C:\Program Files\`, for example `C:\ShadowHeartsNocturne` or `D:\Games\ShadowHeartsNocturne`.
2. Run `Shadow Hearts Nocturne.exe`. If no games are installed yet, the 3-step setup walkthrough opens.
3. Step 1: click **Scan ROM Folder...** and it identifies the games from the disc headers, including the optional Japanese Director's Cut discs for *Covenant* (`SLPS-73214`). You can also browse to each disc by hand.
4. Step 2: click **Install & Build Games**. On a fresh PC it first downloads the portable toolchain into `tools\portable\` inside your Nocturne folder. Then it unpacks and checks each disc, translates the game code to C++20 and compiles `games\<slug>\game.dll`.
5. Step 3: when it's done you land in the Soul Chronicle Hub. Click **PLAY**.

If you'd rather use a terminal, `Install Shadow Hearts Nocturne.cmd` and `Shadow Hearts Nocturne Setup.cmd` do the same job.

## Discs

| Game | Serials | Formats |
|---|---|---|
| Koudelka | NTSC-U `SLUS_010.51` to `011.02`. PAL (runs at 50 Hz) `SLES_028.97` to `329.01`. NTSC-J `SLPS_024.60` to `024.63`. PAL and JP overlays are still in progress. | `.bin`+`.cue` (Mode 2/2352), `.chd` |
| Shadow Hearts | NTSC-U `SLUS_203.47`. PAL `SLES_506.77`, `SLES_508.22`. NTSC-J `SLPS_250.41`, `SLPS_734.18` | `.iso`, `.chd`, `.cso`, `.bin`+`.cue` |
| Shadow Hearts: Covenant | NTSC-U `SLUS_210.41` (disc 1), `SLUS_210.44` (disc 2). PAL `SLES_820.30`, `SLES_820.31`. NTSC-J `SLPS_253.34`/`.35`, Director's Cut `SLPS_732.14` (both discs), `SLPS_732.15`, `SLPM_732.14`/`.15`, `SLPM_658.88` | `.iso`, `.chd`, `.cso`, `.bin`+`.cue` |
| Shadow Hearts: From the New World | NTSC-U `SLUS_213.26`. PAL `SLES_547.11`. NTSC-J `SLPM_660.70`, `SLPM_660.71` | `.iso`, `.chd`, `.cso`, `.bin`+`.cue` |

Some things worth knowing:

- Put all your discs in one folder. The scan looks up to 4 subfolders deep and reads `SYSTEM.CNF` or the PS1 header to tell what each disc is.
- `.chd` files compressed with ZSTD, LZMA, zlib or FLAC all work.
- Files that are the same on several discs are only stored once (NTFS hardlinks for *Covenant*, a shared manifest for *Koudelka*). Disc swaps happen on their own in game.
- Both Japanese *Shadow Hearts II: Director's Cut* discs say `SLPS_732.14` in `SYSTEM.CNF`. Setup tells them apart by the ISO9660 volume descriptor (byte 190 is `'0'` on disc 1 and `'1'` on disc 2). Scanned together with US *Covenant*, you get to choose US only, Director's Cut, or Director's Cut UnDub, and both DC editions get packed so you can switch later. Scanned on their own, Setup installs the Japanese Director's Cut as its own game.
- Fan translations: pass `--patch <file.xdelta>` (SH1, SH3) or `--patch1 <d1.xdelta> --patch2 <d2.xdelta>` (Covenant) to patch a clean Redump ISO without touching the original. `.xdelta`, `.xdelta3` and `.vcdiff` work. More in [LOCALIZATION.md](LOCALIZATION.md).
- PS2 PAL discs default to 50 Hz. `--ntsc` forces 60 Hz, which some patches want. Mods that rely on NTSC-U memory addresses stay off on PAL and relocated discs. RetroAchievements only loads for disc versions it has linked to a set, and patched discs usually aren't.

## Updating

In the launcher, click **Updates** (the `↻` icon, bottom left) and pick a channel:

- Stable (`main`): the better-tested builds.
- Nightly (`nightly`): newer fixes and features, less testing.

Then click **Quick Update — Restarts Launcher**. It downloads the engine files (`Shadow Hearts Nocturne.exe`, `engine\nfg_ps2.exe`, `engine\nfg_psx.exe`, `engine\nfg_texconv.exe`), checks their SHA-256, updates the bundled mods without touching your `settings.json`, checks your `game.dll` files are still compatible, and restarts. If an update changed the game module ABI (the PS2 ABI v2 change for ultrawide was one), a console opens and rebuilds just the affected `game.dll`. Saves, keys and mods are kept.

From a terminal:

```powershell
.\tools\portable\python\python.exe scripts\nocturne_update.py --channel nightly
```

## Shortcuts and Steam

`Shadow Hearts Nocturne.exe --play <game>` starts a game without showing the launcher. That's what you want for a desktop shortcut, a non-Steam game in Steam, or Playnite and LaunchBox. The game names are `koudelka`, `sh1`, `sh2` and `sh3`, for example:

```text
"C:\ShadowHeartsNocturne\Shadow Hearts Nocturne.exe" --play koudelka
```

Extra flags:

- `--fullscreen` or `--window` overrides your saved fullscreen setting.
- `--slot <0-9|auto>` (or `--load-slot`) loads a save state on boot. `auto` loads the latest area autosave, as in `--play sh2 --slot auto`.

## Covenant Director's Cut upgrade (Beta)

You need US *Shadow Hearts: Covenant* already installed (`games\sh2-covenant\disc1_files\` and `disc2_files\`) and your own dumps of both Japanese *Shadow Hearts II: Director's Cut* discs (`SLPS-73214`, raw `.iso` or `.bin`).

The upgrade never changes your base install. The Director's Cut files go into `games\sh2-covenant\dc_pack\` and get mounted over the base discs at boot. `game.dll` knows the `FIELD.BIN` checksums of both the original and the Director's Cut, so no rebuild is needed. Setup builds both editions (`--edition both`):

- Regular: the English dub plus the Director's Cut content. That's 155 extra files: Nahash Temple, Sea of Woods, Deeper Neam Ruins, Dog Shrine, the Ring Soul quizzes, the DC opening (`DEMO.LSD`), disc 2's `N125.LSD` with the US subtitles grafted in, the 11th "Beautiful Fool" costume, and English versions of the DC scripts.
- UnDub: all of the above, with Japanese voices for battle, field and the 48 kHz cutscene tracks. Subtitles and menus stay in English.

Once both are built, the DC button in **Settings -> Advanced & Maintenance** (or **Mods & Packs**) switches between them right away. Old v1.1 installs that used `.us_orig` files get migrated. If you only have the Japanese Director's Cut, you don't need this upgrade at all: Setup installs it directly.

Three ways to run it:

- Launcher: pick *Covenant*, go to **Settings -> Advanced & Maintenance** (or **Mods & Packs** with Beta on) and click **Upgrade Covenant to Director's Cut**. The launcher closes, builds `dc_pack\`, updates the checksums and opens again.
- Setup script: `Shadow Hearts Nocturne Setup.cmd`, option `[D]`, or run `"Shadow Hearts Nocturne Setup.cmd" upgrade-sh2-dc`.
- Fresh install: put the `SLPS_732.14` discs in the folder you scan and pick an edition.

For testing, the `DirectorsCutWarpQA` mod (in `assets/mods/sh2-covenant/`, copy or import it into `games\sh2-covenant\mods\`) turns **NEW GAME** on the title screen into a warp to Nahash Temple, Deeper Neam Ruins, Sea of Woods, Dog Shrine or a Ring Soul quiz, without touching your real saves.

Please report script, dialogue, audio or dungeon transition bugs on [GitHub Issues](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/issues).

## Koudelka background upscaling (Beta)

Most of Koudelka's rooms are painted pictures, drawn as small 16x16 tiles. Rendering above 1x can't add detail to a painting, so each of its pixels just becomes a big square. **Background Upscaling** draws those tiles smoothly instead, as one picture across the tile edges. Characters, the HUD, menus and text stay as they are, and parts of the room that stand in front of the characters stay in front.

Turn it on under **F1 -> Settings -> Graphics** or in the launcher's Settings with Koudelka picked (both need Beta on). It needs the D3D11 renderer and a scale above 1x. Rooms made of 3D floors, like the first one, already get the 3D filter and look the same either way.

## Koudelka GPU Thread (Beta)

Normally one CPU core runs the game and does all of Koudelka's drawing too. **GPU Thread** moves the drawing onto a second core, so the two run side by side. The picture is exactly the same. What you get is a much faster Turbo (Max), and a little more room on slower PCs.

Turn it on under **F1 -> Settings -> Graphics** or in the launcher's Settings with Koudelka picked (both need Beta on). It works with either renderer and with model swaps. It switches itself off during co-op.

## Koudelka model swaps (Beta)

You can replace Koudelka, Edward and James with your own rigged `.glb` models, in rooms, scenes and battles. It only works on the D3D11 renderer, and how good it looks depends a lot on the model's proportions and rig.

1. Pick Koudelka in the launcher and make sure **Renderer** is set to D3D11 in Settings.
2. Install `NFG-ModelOverhauls` from **Mods & Packs -> Catalog** (needs Beta on).
3. Put your glTF 2.0 `.glb` (from Meshy.ai, Blender, Mixamo, Rigify and so on, up to 96 bones) in `games\koudelka\mods\NFG-ModelOverhauls\models\`, named `koudelka.glb`, `edward.glb` or `james.glb`. Anyone without a file keeps the original model.
4. Turn the mod on in **Mods & Packs -> Mods**, or in game under **F1 -> [BETA] Gameplay Mods**.

When running with `--mod-dev`, `F9` reloads the model without restarting. The swap is visual only, so it's safe in co-op. `NFG-ModelOverhauls` replaces the older `KoudelkaModelSwap`. If you have that one it keeps working. To move over, copy your `.glb` files to the new folder and turn the old mod off.

## Koudelka hats (Beta)

Koudelka, Edward and James can wear hats in rooms, scenes and battles, on the original models and on swapped ones. Only how they look changes. Movies are prerecorded, so there are no hats in them.

1. Turn Beta on, open Koudelka's **Settings -> Gameplay & Audio** and turn on **Hats**. Hats need Direct3D 11 and PGXP, so the launcher turns those on too if they are off.
2. Use the arrows next to each character to step through the hats and pick one. Santa Hat, Elf Hat, Reindeer Antlers, Witch Hat, Top Hat and Crown come with Nocturne. **No Hat** leaves that character bareheaded.
3. **Hat Size** and **Hat Height** under each character adjust that character's hat only.

The same rows are in the game under **F1 -> Settings -> Controls**, and changes there show right away, even though the game is paused.

On any settings page of the `F1` menu, press `V` (Triangle on a controller) or click **Compact View** to shrink the menu to one slim bar with the setting you are on. Up and down move to the next setting, left and right change it, and you can drag the bar by its top edge. Press `V` again or go back for the full menu. It works in all four games.

**Your own hats.** **Add Hats...** copies one or more `.glb` models (or `.gltf` with the data embedded) into `games\koudelka\hats\`, and they join the list under their file names. You can also put files there yourself. Delete a file to remove the hat.

- Embed the textures in the `.glb`. Plain material colours work too, and it needs no rig.
- Up is +Y and the front is +Z. That is Blender's normal glTF export of a hat that faces you in front view.
- Any scale works. The opening is measured from the lowest fifth of the model and fitted to the head, so a hat with a wide brim comes out too small until you raise its size.
- To fix the fit of one hat only, put a text file with the same name next to it, such as `fez.ini` for `fez.glb`. Every line is optional:

```ini
size = 1.4
up = 0.1
forward = 0
left = 0
pitch = 0
roll = 0
turn = 0
```

`size` 1 makes the opening as wide as the head. `up`, `forward` and `left` are in head widths, the last three are degrees.

## HD texture packs

Each pack goes in its own folder: `games\<slug>\texture_packs\<PackName>\`. The older locations (`games\<slug>\mods\textures\` and a mod's own `textures\` folder) still load too.

Turn packs on and off and set their order in **Mods & Packs -> Textures** (needs Beta on). Packs higher in the list win. In game, **F1 -> Settings -> [BETA] HD Packs** has the on/off switch and a reload button for when you edit files.

For SH1, SH2 and SH3 you can make your own 4x pack. In **Mods & Packs**, click **Extract Disc Textures (Offline `.PKB`)** to dump the textures into `games\<slug>\dumps\textures\`, then **AI 4× Texture Upscale**. It downloads `realesrgan-ncnn-vulkan` and writes a pack into `texture_packs\` that you can turn on.

## HD cutscene packs

Put replacement `.mp4` cutscenes in `games\<slug>\video_packs\<PackName>\` (older `mods\fmv\` and per-mod `video\` folders also work). Turn them on with **HD Video Packs** in **Mods & Packs**, or in game under **F1 -> Settings -> [BETA] HD Packs**.

For SH1, SH2 and SH3, the **Dump & AI Upscale FMVs** button in **Mods & Packs** makes 2x, 3x or 4x versions of your own cutscenes with Real-ESRGAN and ffmpeg.

## Mods (Beta)

The mod engine works on all four games and has four layers:

1. File replacement: a mod's `files/` folder overrides disc files, plus textures (`textures/`), cutscenes (`video/`) and Koudelka `.glb` models (`models/`).
2. `.pnach` memory and code patches in `patches/`, the same format PCSX2 uses.
3. Lua 5.4 scripts in `scripts/`, with hooks like `on_boot`, `on_frame`, `on_battle_win` and `on_ring_result`, a 2D drawing canvas, saved data per mod, and settings that show up in the menus.
4. Native C++ plugins built against [`sdk/nocturne_mod_api.h`](../sdk/nocturne_mod_api.h). These are off unless you set `allow_native_plugins = 1`.

To install mods, open **Mods & Packs** (needs Beta on). The **Catalog** tab has the 4 official mods: `NFG-ModelOverhauls`, `NemetonLantern` and `NocturneDurabilityMod` for Koudelka, and `Judgment Ring Assist` for the PS2 games. **Import `.zip / .nocturne-mod`** installs anything else. There are more experimental mods in `assets/mods/` (`NemetonTracker`, `ChronicleUnleashed`, `DirectorsCutWarpQA`, `CrimsonFlow`, `EclipseChallenge`, `PartyVitalsHUD`, `NocturneQoL`) that you can import by hand. You can turn mods on and off, reorder them and change their settings in the launcher or in game under **F1 -> [BETA] Gameplay Mods**.

To make mods, start with the [modding guide](MODDING_GUIDE.md) and the [Mod Studio README](../tools/mod_studio/README.md), then run `Launch Mod Studio.cmd`.

## Co-op (Beta)

Co-op has only been played for real on Koudelka with 2 players, and it holds up well enough for a full playthrough there. Koudelka's 3-player mode and all of the PS2 co-op code haven't been tested live yet. If something goes wrong, press `F10` and attach the telemetry file (below) to a GitHub issue.

Hosting:

1. In the launcher, pick the game and open the **Co-op Lobby** tab.
2. Enter your player name and a campaign name. Co-op saves go in `games\<slug>\coop_saves\<campaign>\`, apart from your solo saves.
3. Assign party slots (P1 to P3 on Koudelka, P1 to P4 on the Shadow Hearts games).
4. Click **Host Room**. You get a 6-character room code from the public relay at `137.131.24.235:47191`. Clear the relay field for LAN only, or point it at your own relay (`tools/nfg_coop_relay/coop_relay.py`).
5. Send the code to your friends and click **Launch Together** once everyone's in.

Joining: everyone needs the same build, so run Quick Update first. Open the Co-op Lobby for the same game, enter the room code (or the host's IP:port on a LAN) and click **Join Room**. Your game starts when the host launches. It tries a direct connection first and falls back to the relay.

In game:

- `F6` passes control to the next player or asks for it back. The host can double-tap `F6` (within 3 seconds) to take control back right away.
- `F7` cycles emote pings.
- `F10` cycles the debug overlay (off, compact, full) with ping, direct or relay, resends and recent events. While it's on, it writes telemetry once a second to `%TEMP%\nocturne_coop_live.txt`, and deletes the file when you turn it off.
- On the PS2 games, **F1 -> Settings -> Controls** has the co-op options (auto battle turns, relay combos, HUD, pings, slot owners) and a manual resync.

## RetroAchievements (Beta)

Achievements come from [RetroAchievements](https://retroachievements.org), in casual mode only. You need a free account there.

1. Turn on **Experimental / Beta Features** in the game's settings.
2. In the launcher, pick the game, open **Misc** and the **RetroAchievements** tab, and log in. Your password is sent to RetroAchievements once and never saved; only the login token is kept, encrypted, in `user\`.
3. Start the game. A note tells you how many you have unlocked, or that the disc has no set. The full list is in **F1 -> RetroAchievements**, and after you close the game the launcher shows it too, with badges.

It stays off in co-op. Koudelka, Shadow Hearts and Covenant have sets; From the New World has none yet. Cheats pause achievements while they are on. Mods only pause them when they change the game: one with `.pnach` patches or a plugin pauses them while it is on, and a script pauses them from the first time it writes game memory, presses buttons, or gives cash, EXP, HP or MP. Texture, video and model swaps and HUD-only scripts never pause anything. **F1 -> RetroAchievements** names the mod that paused them and why; turning that mod off resumes them. The Director's Cut changes the game too, so an achievement can misbehave with it on. If one doesn't unlock the way it should, report it on our GitHub, not to RetroAchievements. **Log out** on the same page removes the saved login.

## Saves

- PS2 memory cards are `games\<slug>\memcard.ps2`, a standard 8 MB card that PCSX2 and MyMC can open.
- Koudelka's card is `games\koudelka\memcard.mcr`, a standard 128 KB PS1 card that DuckStation and MemcardRex can open.
- Rotating backups go in `games\<slug>\backups\`.
- Save states live in `games\<slug>\states\` as `slot_0.state` to `slot_9.state`. `Ctrl + Numpad 0-9` saves to a slot and `Shift + Numpad 0-9` loads one (in co-op, loading syncs your partners too). PS2 states are LZ4-compressed with thumbnails, and there's an optional area autosave (`autosave.state`) that skips battles and cutscenes. Koudelka states are uncompressed and don't have an autosave yet.
- Before trying a new nightly, back up with **Export Full Save & State Bundle** (in **Saves**, or **Settings -> Advanced & Maintenance**). It makes a `.nocturne-save.zip`.

## VU1 program cache (PS2)

PS2 games send small vector programs to the VU units while you play. Nocturne compiles ones it hasn't seen in the background (into `vu1-live\`) so the game doesn't stall. You can bake everything it has collected into `game.dll` so it doesn't have to compile them again: open **Settings -> Advanced & Maintenance** (or **Mods & Packs -> System Health** with Beta on) for SH1, SH2 or SH3, look at **VU1 Microprogram Cache**, and click **Bake Captured VU1 Programs** if it lists any. Option `[9]` in `Shadow Hearts Nocturne Setup.cmd` does the same. It takes about 5 to 15 seconds.

## Controls

Xbox, DualShock 4, DualSense, Switch Pro and DirectInput controllers work through SDL2 and can be plugged in or out while playing. Remap in **F1 -> Settings -> Controls -> Remap Keyboard & Mouse Controls**, or edit `games\<slug>\keys.ini`.

The function keys are for the engine and launcher, `Ctrl`/`Shift` + numpad is for save states, and the number row is left for games and mods.

| Key | PS2 games | Koudelka |
|---|---|---|
| `Ctrl + Numpad 0-9` | Save state to that slot | Same |
| `Shift + Numpad 0-9` | Load that slot (syncs co-op partners) | Same |
| `F1` (or `Start+Select`, or `Guide`) | Open or close the quick menu | Same (the game doesn't see the button press) |
| `F2` | Cycle picture look (6 styles) | Scanlines on or off (Beta) |
| `F3` (or `L3`) | Turbo on or off (Beta, not in co-op) | Same |
| `Tab` | Hold for turbo (Beta). Also hides the HUD in photo mode | Hold for turbo (Beta), hides the HUD in photo mode |
| `F4` | Photo mode: freeze, frame step, pan, zoom, tilt, hide HUD | Same |
| `F5`, `F8` | Free for mods and co-op. You can bind quick save and load here | Same |
| `F6` | Previous save slot (co-op: pass control, host double-tap takes it back) | Same |
| `F7` | Next save slot (co-op: emote ping) | Same |
| `F9` | Write a diagnostic report (with `--mod-dev`: reload mods) | Same |
| `F10` | Debug overlay off, compact or full, plus co-op telemetry (with `--mod-dev`: mod inspector) | Same |
| `F11` (or `Alt+Enter`) | Borderless fullscreen | Same |
| `F12` | Screenshot of just the game, aspect corrected | Same |
| `1` to `0` (number row) | Game and mod keys (`5` NocturneQoL, `7` PartyVitalsHUD, `9` DirectorsCutWarpQA) | Game and mod keys (`8` NocturneDurabilityMod or NemetonTracker) |
| `*` (numpad, or `Shift+8`) | Sent to Lua mods as `on_hotkey("*")` | Same (NemetonLantern uses it) |
| `Q` / `E` (or `L1` / `R1`) | Switch menu tabs or achievement types | Same |

Quick save and quick load have no key by default. Bind them in **F1 -> Settings -> Controls -> Remap Keyboard & Mouse Controls**.

Controller combos can be changed in `keys.ini`: `hotkey_menu_pad` (default `Start+Select`), `hotkey_ffw_toggle_pad` (default `L3`) and `hotkey_ffw_hold_pad` (default `None`, so `R3` is free for the Quick Map). Join buttons with `+`, like `L1+R1+Start`, or use `None`.

Quick save, quick load, photo mode and screenshots can get controller combos too, in `keys.ini`: `hotkey_quicksave_pad`, `hotkey_quickload_pad`, `hotkey_photo_pad` and `hotkey_screenshot_pad`. They have none by default. They don't work while the `F1` menu is open.

**Button Icons** (needs Beta on) shows your controller's own buttons in our menus. It starts on **Auto**, which follows the last device you touched: a controller gets its own button pictures, the keyboard gets your keys. Change it in **F1 -> Settings -> Controls**, or in the launcher's Settings. It covers the `F1` menu, photo mode, the messages on screen, the card duel window and the launcher, card duels included. Some controllers and tools like Steam Input report themselves as an Xbox controller; if the icons are wrong, pick **Xbox**, **PlayStation**, **Nintendo** or **Generic** by hand. The button pictures inside the games themselves don't change.

**Item Descriptions** (Koudelka, needs Beta on) tells you what the highlighted item does while you move through the item list: in the free space beside the list in the field, and above the list in battle. The words come from the game's own Examine pages on your disc, so they stay in English. Turn it on in **F1 -> Settings -> Controls**, or in the launcher's Settings on the Gameplay & Audio tab.

**Quick Map** (Koudelka, needs Beta on): press R3 while you walk and the game's map opens; press it again to go back. It works the game's own menu for you (the buttons you set in the game's Config), so the map is up after about two seconds. Turbo is on L3. If you bind R3 to turbo yourself in `keys.ini`, only a short tap opens the map. It does nothing in battles, events, or a save room while the circled S is up, and it is off in co-op. It is on by default; turn it off in **F1 -> Settings -> Controls**, or in the launcher's Settings on the Gameplay & Audio tab.

**Examine Hint** (Koudelka, needs Beta on): the game marks nothing you can examine. With this on, a small prompt shows in the lower right corner while pressing Look/Open where you stand would do something: examine an object or open a door. It goes by the same rule the game uses, including the way you face, so turning away hides it. It names the button you set for Look/Open in the game's Config. It is off in co-op. Turn it on in **F1 -> Settings -> Controls** or in the launcher's Settings.

**Subtitles** (Koudelka, needs Beta on) shows your own subtitle files in the cutscenes and movies. Nocturne does not come with any subtitles, because the game's script isn't ours to share. Put `.srt` files in `games/koudelka/subtitles/en/`, or in `subtitles/custom/` for ones that should always win. Name each file after its scene: `SC01.srt` to `SC20.srt` for the movies, `SC00.srt` for the opening, and `SC01_0.srt` to `SC21_0.srt` for the cutscenes played with the game's own models. Other languages go in a folder with the language code, like `subtitles/fr/`. Times count from the start of the scene (for `SC10.srt`, the release version: with the prototype's longer Ogden movie imported, the lines are moved to fit), and a file you edit is read again the next time the scene starts. Turn it on in **F1 -> Settings -> Controls** or in the launcher's Settings.

**Make English Subtitles** (Koudelka, needs Beta on): no subtitle files? Your PC can write them from the voices on your own discs. The button is in the launcher under **Mods & Packs -> System Health** and in **Settings -> Advanced & Maintenance**. It explains itself first, then downloads [Whisper](https://github.com/ggml-org/whisper.cpp), a free speech-to-text tool, and its English model once, about 500 MB. It covers the cutscenes and the movies, and takes about half an hour on a recent laptop, longer on older PCs. You can close the window at any time and go on later. The files go to `subtitles/en/`, together with `lines_to_check.txt`, a list of the lines it was unsure about. Expect some mistakes, mostly in shouted scenes. Correct a line in the `.srt` file and the tool leaves that file alone from then on; to have a scene made again, delete its file and press the button again. If you already have your own files, pick **Use my own files**: it opens `subtitles/custom/` and downloads nothing.

**Take From Party** (Koudelka, needs Beta on): in Equip the game greys out anything another character has on. With this on, a hint beside the list names who has it, and pressing confirm on it moves it over. The other character is left with None (Bare-Handed for a weapon), and the game recalculates both, because it works the game's own Equip screens for you: back out, R1 to them, None, R1 back, pick the item. It takes about two seconds and uses the buttons you set in the game's Config. It is off in co-op. Turn it on in **F1 -> Settings -> Controls** or in the launcher's Settings.

## Troubleshooting

### Windows says "Windows protected your PC"

That happens with any unsigned `.exe` or `.cmd` from GitHub. Click **More info**, then **Run anyway**. `Install Shadow Hearts Nocturne.cmd` is a plain text script, so you can open it in Notepad and read it first.

### Antivirus flags `game.dll`, `clang++.exe` or the launcher

The setup builds unsigned programs on your PC, and some antivirus tools don't like that. Add your Nocturne folder as an exclusion (**Windows Security -> Virus & threat protection -> Exclusions -> Add a folder**). If something got quarantined, restore it, or run `Shadow Hearts Nocturne Setup.cmd` and pick `[T]` Repair Toolchain.

### Disc not recognized, or wrong region

Check your disc against the table in [Discs](#discs). PAL discs run at 50 Hz (`--ntsc` forces 60 Hz on PS2), and SH2 and SH3 find their overlays on their own. PAL and JP builds of SH2 and SH3 get widescreen and trophies that are found by signature scanning. Anything that depends on NTSC-U addresses (some trophies, 60 FPS, some mods) stays off.

Japanese and fan-translated discs (Chinese, English) are recognized, but we only own NTSC-U discs, so nobody on the team has played through them. Reports are welcome.

### Koudelka won't unpack, or has no voices or FMV

You need all 4 discs as raw `.bin`/`.cue` (Mode 2/2352) or `.chd`. A 2048-byte `.iso` rip of a PS1 game is missing the XA audio and video data and won't pass the check. Keep each `.cue` next to its `.bin` files.

### Black screen, DX12 or Vulkan crash, low VRAM warning

1. Update your GPU driver.
2. Check that `dxcompiler.dll` and `dxil.dll` are there, in **Settings -> Advanced & Maintenance** (or **Mods & Packs -> System Health** with Beta on). If they're missing, run `Shadow Hearts Nocturne Setup.cmd` and pick `[T]` Repair Toolchain.
3. Lower the resolution scale (2x or 4x), or switch **GPU API** between Vulkan and Direct3D 12 in **Settings -> Graphics** or **F1 -> Settings -> Graphics**.
4. On Koudelka, try the other renderer (D3D11 or software).

### Crackling audio, or the Judgment Ring feels off

Turn on **Audio Time-Stretch** in **F1 -> Settings -> Audio**, which smooths the sound over small frame drops. The games run at a fixed 60 Hz (50 Hz on PAL), so ring timing doesn't drift. For the lowest input lag, set **Present Mode** to Immediate (VSync off) in **F1 -> Settings -> Graphics**.

### Co-op won't connect or gets out of sync

1. Make sure everyone ran Quick Update and is on the same build.
2. Allow `Shadow Hearts Nocturne.exe`, `engine\nfg_ps2.exe` and `engine\nfg_psx.exe` through Windows Firewall.
3. Make sure everyone has the same relay in the Co-op Lobby (default `137.131.24.235:47191`, or empty for LAN).
4. The host can double-tap `F6` to take control back. You can also resync from `F1`, or load a save state.
5. Co-op is beta and only tested on Koudelka. Press `F10` and attach `%TEMP%\nocturne_coop_live.txt` to a GitHub issue.

### Controller not detected, or double inputs

If Steam is running, turn off Steam Input's desktop configuration, or start the game from Steam with `--play <game>`. Plug the controller in before starting, or unplug and replug it. Check the mapping in **F1 -> Settings -> Controls**.

### Reporting a bug

See [Reporting bugs](../README.md#reporting-bugs) in the README. In short: **F1 -> Capture Bug Snapshot** in game, or the bug icon at the top right of the launcher. For co-op, add the `F10` telemetry file.

## Folder layout

```text
ShadowHeartsNocturne\
├── Shadow Hearts Nocturne.exe       launcher
├── Shadow Hearts Nocturne Setup.cmd setup, updater, DC upgrade and repair, from a terminal
├── Launch Mod Studio.cmd            mod workbench
├── launcher.ini                     launcher settings, language, co-op defaults
├── install_config.json              update channel, build threads, installed commit
├── bug_reports\                     bug snapshots (.md and .png)
├── logs\                            setup and DC upgrade logs
├── SDL2.dll, dxcompiler.dll, ...    shared DLLs
├── assets\lang\                     the 10 UI languages
├── user\                            RetroAchievements login (encrypted) and ra\ lists and badges
├── library\                         your PDFs and CBZs for the library
├── engine\
│   ├── nfg_ps2.exe                  runs SH1, SH2 and SH3
│   ├── nfg_psx.exe                  runs Koudelka
│   └── nfg_texconv.exe              PCSX2 .dds/.png texture converter
└── games\
    ├── shared\mods\                 mods shared between games
    ├── koudelka\
    │   ├── game.dll                 Koudelka, built on your PC
    │   ├── disc_files\              the 4 discs, unpacked
    │   ├── memcard.mcr              memory card
    │   ├── keys.ini                 video, audio and control settings
    │   ├── cheats\                  GameShark .txt/.cht files (Beta)
    │   ├── states\                  save states
    │   ├── coop_saves\              co-op campaigns
    │   ├── achievements.json        old trophy progress, no longer used
    │   └── screenshots\, mods\, backups\, logs\
    ├── sh1\                         game.dll, disc_files\, memcard.ps2, screenshots\, ...
    ├── sh2-covenant\                game.dll, disc1_files\, disc2_files\, dc_pack\, dc_upgrade.json, ...
    └── sh3-ftnw\                    game.dll, disc_files\, memcard.ps2, screenshots\, ...
```

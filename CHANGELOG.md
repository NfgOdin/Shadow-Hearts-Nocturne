# Changelog

What changed since v1.0.0, newest first. To get it: **Updates** (the `↻` icon, bottom left of the launcher), then **Quick Update**. New changes reach the Nightly channel first.

## Since v1.0.0

### Covenant Director's Cut: talking to Shintaro no longer locks the game

- Talking to Shintaro in the Forest of Wind stopped the game from taking any input, so the Sea of Woods could not be reached (issue 48). His first conversation was missing from the upgraded map. It plays now and puts the Sea of Woods on the world map.
- This is made by the upgrader, so run the Director's Cut upgrade again to get it. Your saves are fine.

### Foliage Sway no longer slows the game down

- **Foliage Sway (Beta)** copied every texture the game loaded a second time while it was on, which cost several frames a second in busy scenes. It skips that copy now. **Arachnophobia Mode (Beta)** did the same and is faster too.
- **Foliage Sway** only shows up in Covenant now. The leaves it knows are all from Covenant's forests, so in Shadow Hearts and From the New World it slowed the game and moved nothing.

### From the New World: area changes no longer freeze on a black screen

- Walking into some areas could leave the screen black for good. Fast SSD Disc Loading filled the game's loading buffer faster than the game could empty it.
- From the New World now always loads at the speed of a real PS2 drive. In the area we measured, the black screen is as short as before, because the game spends that time unpacking.
- **Fast SSD Disc Loading** has no effect in this game, and the launcher and the `F1` menu say so. The other games load as fast as before.

### Koudelka: hats, and a smaller F1 menu

- **Hats (Beta)** puts a hat on Koudelka, Edward and James in rooms, scenes and battles. Santa Hat, Elf Hat, Reindeer Antlers, Witch Hat, Top Hat and Crown are included. Turn it on in Koudelka's **Settings -> Gameplay & Audio**, then use the arrows to pick one for each character.
- Each character has their own **Hat Size** and **Hat Height**.
- **Add Hats...** takes your own `.glb` models. The Player Guide explains how to make one fit.
- The same rows are in game under **F1 -> Settings -> Controls**, and changes show right away even though the game is paused.
- Hats need Direct3D 11 and PGXP. Movies are prerecorded, so there are no hats in them.
- **Compact View** shrinks the `F1` settings to one slim bar, so you can see the picture while you change things. Press `V`, Triangle on a controller, or click the button. It works in all four games.

### Koudelka: make English subtitles on your PC

- **Make English Subtitles (Beta)** listens to the voices on your own discs and writes subtitles for the cutscenes and the movies. It is in the launcher under **Mods & Packs -> System Health** and in **Settings -> Advanced & Maintenance**.
- It asks first. It downloads Whisper, a free speech-to-text tool, and its English model once, about 500 MB. Everything after that happens on your PC, and the voices and subtitles stay there.
- Already have `.srt` files? Pick **Use my own files** instead. Nothing is downloaded, and your files always win over the made ones.
- The text is made automatically, so expect some mistakes. You can fix any line, and the tool never replaces a file you changed.
- With the prototype's longer Ogden movie imported, the lines for that movie wait for its extra 12 seconds.
- The box behind the subtitles is more see-through, and the letters have a dark outline.

### Koudelka: subtitles from your own files

- **Subtitles (Beta)** shows your own `.srt` files in Koudelka's cutscenes and movies. Put them in `games/koudelka/subtitles/en/`, named after the scene, like `SC01.srt`. The Player Guide lists the names.
- The lines follow the scene itself, so pausing, fast forward and save states keep them in time.
- No subtitles are included. It is off by default, in **F1 -> Settings -> Controls** and in the launcher's Settings.

### Koudelka: the longer Ogden movie without subtitles

- **Import Extras From Your Other Koudelka Discs** now asks whether you want the prototype's longer Ogden movie with or without its Japanese subtitles. Without them, the picture comes from your US disc wherever both versions show the same thing, so nothing is blurred or cropped. The extra 12 seconds are still there, and the voices are still Japanese.
- Already imported it? Run the import again and pick the version you want. It needs your prototype disc 3.

### Covenant Director's Cut: save names and help lines

- Saves made in the Nahash Temple and the Sea of Woods now show where they were made, instead of an empty name.
- Iron Claw and Punishment have a proper help line in battle. Both said "Unknown".
- These are made by the upgrader, so run the Director's Cut upgrade again to get them.

### Settings at the top, and the F1 menu in your language

- The launcher's **Settings** button (the gear) is now in the top bar, next to the language flag. The copies on the hub and in the sidebar are gone.
- Game settings in the launcher are grouped more clearly, and Koudelka and the PS2 games list the same groups in the same order. The PS2 games also get the **CRT Scanlines** setting (Beta) that was missing from their Post-FX page.
- **The `F1` menu is translated into all 10 languages.** It was mostly English before. It uses the same setting names as the launcher, and help texts take two lines instead of being cut.
- The short messages in the launcher and in game are translated too, such as the ones for saving, changed settings, imports, backups and co-op connection errors. Long ones wrap instead of being cut off.
- More than 260 German, French, Spanish, Portuguese and Italian texts got their missing accents and umlauts back.
- Fixed text that was cut off or overlapping in several places, such as long button labels and slider values.
- **Soul Tarot is translated**: menus, rules, the duel and its log, card abilities, lore and how to get each card. So are the System Health tab, the settings view of each mod, the Ring Dojo, the book reader, the co-op messages in game, photo mode and the memory card errors.
- Still in English on purpose: card, character and game names, the text a mod's author wrote, and developer tools such as the F10 overlay and log files. Details that come from the updater or from Windows can also show up in English. If a translation reads wrong, [LOCALIZATION.md](docs/LOCALIZATION.md) explains how to fix it.

### Koudelka's Quick Map is on by default

- **Koudelka (Beta): Quick Map** is now on by default, so with Beta on, R3 opens the map while you walk. It is switched on once for everyone when the launcher next opens; if you don't want it, turn **Quick Map (tap R3)** off under **F1 -> Settings -> Controls & Disc** or in the launcher's Gameplay & Audio settings, and it stays off.

### Koudelka's Quick Map on R3 again, and a smarter AI Player

- **Koudelka (Beta): Quick Map** works again. R3 was still set to hold Fast Forward, so tapping it on the map turned Fast Forward on for a moment, the tap got read as a hold, and the map never closed. R3 is now only the Quick Map and it reacts as soon as you press it, to open the map and to close it. Fast Forward is on L3 (press to turn it on or off), and Tab still holds it on the keyboard. This also frees R3 in the Shadow Hearts games, where it now goes to the game. If R3 does nothing, check that **Quick Map (tap R3)** is on under **F1 -> Settings -> Controls & Disc**.
- **Koudelka:** the Controls page under **F1 -> Settings -> Controls & Disc -> Remap Keyboard & Mouse Controls** now lists L3 and R3, so you can pick the keyboard keys for Fast Forward and the Quick Map.

### AI Player (Beta, nightly): auto-battle that plays like a party

- Edward and James walk up to the enemy before attacking instead of waiting for it to come to them, so battles end in about half the turns.
- **Party roles:** tank, fighter, healer and mage, set once with the `roles` command (defaults: Koudelka mage, Edward tank, James healer). Healers heal, mages cast, and it learns from each battle: a spell or attack that heals an enemy is never used on that kind of enemy again.
- It keeps going battle after battle: it takes the items after a win, attacks the weakest enemy in reach, and on a level-up waits for you to spend the bonus points before carrying on.
- It uses items: potions when someone is close to dropping, Antidotes and Panaceas against poison, and Listels when a mage runs out of MP. Nearly dead enemies in reach get finished off first.

### Covenant fixes, Auto Update, and Koudelka's No Random Battles

- **Covenant:** SSAO and SSGI no longer flicker in the forest with the Hardware GS (Beta), and a patch at the top left of the screen gets its shading back.
- **Covenant:** the Aruze logo movie at boot no longer freezes with **60 FPS Gameplay** on.
- **Hardware GS (Beta):** with **SSAO Ambient Occlusion** on, the HUD, menus and SH1's Judgment Ring no longer pick up shadows from the scene behind them.
- With **Sharp-Bilinear 3D Textures** on, stretched floors and walls (SH1's battle floors, trees and roofs) no longer break into hard squares.
- **Koudelka (Beta): No Random Battles.** Turn it on in the launcher or under **F1 -> Settings -> Controls & Disc** and walking never starts a random battle; story battles still happen. Achievements pause while it is on, and it is off in co-op.
- **Koudelka:** fixed a battle that could hang while loading, with only the party on the battle floor and no enemy or menu.
- **Auto Update** is a new setting on the launcher's Updates page. It downloads updates when the launcher opens and installs them when you close it.
- The launcher's game pages show the real RetroAchievements count instead of the old trophy numbers.
- The launcher's Controls page scrolls far enough again to reach every Koudelka option, and Koudelka's Gameplay & Audio card no longer runs past its border.

### AI Player (Beta, nightly)

- **AI Player Bridge [BETA]** is in the Mod Catalog on the Nightly channel, for Koudelka. The nightly download now carries the built bridge and the AI Player program (`tools\ai_player`), so nothing needs building. Install it from the catalog, set `allow_native_plugins = 1` in Koudelka's `keys.ini`, and run `tools\ai_player\ai_player.cmd` from the install folder. Achievements pause while it is on, and touching your controller takes over at any time.
- `battle` fights every battle for you while you walk: it attacks when it can and waits when it can't, and it stops at low HP or on story scenes.
- `board` prints the battle board chess style: where everyone stands, their HP and who is in melee reach of whom.

### Undo Last Load, and rewind in Koudelka

- **Undo Last Load** is a new row in the `F1` main menu, in all four games. Loaded the wrong save state? It puts the game back as it was just before the load. Use it again to go back to the state you loaded. It's off during co-op.
- **Koudelka can rewind.** Bind **Rewind Hotkey (hold)** under **F1 -> Settings -> Controls & Disc -> Remap Keyboard & Mouse Controls**, then hold the key to step back up to 20 seconds. It has no key until you set one.

### Koudelka (Beta): Quick Map, Examine Hint, Take From Party and mastery gauges

- **Quick Map**: tap R3 while you walk and the map opens; tap again to go back. Holding R3 still fast-forwards.
- **Examine Hint**: a prompt shows when the spot you face can be examined or opened, and over items still lying in the room until you take them.
- **Take From Party**: in Equip, pick a greyed item another character has on and it moves over.
- The Durability Mod shows spell and weapon mastery: how many more attacks or casts reach the next level (**Mastery as Points** in the mod's settings brings back raw points). Its gauges now show for the whole party in the menu, fade in for a few seconds when durability changes, and stay up for their full time with Fast Forward on.
- Key items such as the Mask and Daniel's arm show their own descriptions.
- The prompts, Quick Map and Take From Party follow the buttons you set in the game's own Config. The Save Point Hint only shows in save rooms now, not under every room name.
- All off by default. Turn them on under **F1 -> Settings -> Controls & Disc** or in the launcher's Koudelka settings, with Beta on.
- Beta card drops and the level in save info work again on the later discs.

### Hardware GS (Beta)

- With **HD Crisp-AA** on, Shadow Hearts' pre-rendered rooms are smoothed the way the software renderer does it, instead of showing blocky texels, and without a faint grid along the tile edges.
- From the New World keeps its contrast pass on the graphics card instead of handing it back every frame: 9 to 13% less GPU time per frame at 4x with MSAA 4x on an RTX 2050 laptop, with the same picture.
- From the New World also stops preparing two textures again every frame.

### PS2 fixes

- Rare IOP hangs and out of range reads found in an audit of the PS2 thread, vblank, SIF and sound code are fixed. No game is known to have hit them.
- A picture a game copies inside video memory with a different copy order no longer comes out mirrored.
- In widescreen with the HUD kept in the 4:3 area, window backgrounds and other full-screen shapes are no longer cut short at both sides.
- Changing the resolution scale in the `F1` menu shows right away, not after the menu closes.
- Opening the menu with `Start+Select` no longer lets a stray Start or Select reach the game when you let go.

### Koudelka fixes

- A graphics driver reset or a laptop GPU switch no longer crashes the game; it carries on.
- Deleting a save slot only says it worked when the save is really gone.
- `keys.ini` is written to a new file and swapped in, so a crash or a full disk can't leave it half written.

### Launcher, Updater and setup

- **Quick Update** with a game still open now asks you to close the game first, instead of closing the launcher and leaving the update half done.
- If an update can't replace the engine files, it puts everything back as it was and reopens the launcher so you can try again.
- Setup finds and builds your discs in folders with accented or non-English names, and mods, texture packs, books and install folders named in any language no longer stop the launcher from opening.
- A setting that can't be saved (read-only folder or full disk) now says so instead of showing as saved, for both `keys.ini` and `launcher.ini`.
- Changing a setting in the launcher while a game is open no longer resets what you changed in the game's `F1` menu.
- Picking a file that isn't a memory card in the Memory Card Suite gives a clear message instead of freezing or closing the launcher, and a damaged card pack can no longer make the launcher use huge amounts of memory.
- Co-op only replaces your campaign memory card with a real, whole memory card.
- A mod with a locked or not yet downloaded folder no longer closes the game at start.
- Updating to a dev branch no longer leaves the PS2 games on the software renderer. If F10 shows "Software" after updating to NfgOdin, update again.
- **Special Builds** (Beta, NVIDIA RTX cards): Launcher Settings and Updates can build NFG-RTX (DLSS, Reflex, ray tracing) on your PC. NVIDIA Streamline and Microsoft's shader compiler are downloaded only if you pick it. Set it to Off to go back to Nightly.

### Credits

- Zarukyun joins Feature & Idea Architects for the Koudelka ideas behind Item Descriptions, Quick Map, Examine Hint, Take From Party and the mastery gauges.

### For contributors

- Input recordings now note the widescreen camera and 60 FPS gameplay, so headless replays play the same game, and a replay uses the recording's own memory card in memory only, never writing the player's card. Recordings also note mods and cheats that change the game, and a replay says when they're the likely reason it went another way.
- AI Player: plugin pictures no longer stall Koudelka, and the bridge has watch, press and picture commands.

### Covenant: Foliage Sway

- **Foliage Sway (Beta)**: a slow, gentle breeze moves the leaves, ferns and branch sprigs in Covenant's forests. Everything else stays still, rocks included. It covers the leaf textures found so far.
- Off by default. Turn it on under **F1 -> Settings -> Graphics**, next to Arachnophobia Mode, or in the launcher's Graphics settings (Covenant, with Beta on).

### Covenant: disc 1 flows into disc 2

- The end of disc 1 no longer hangs on a black screen; the game goes on to disc 2 by itself.
- Loading a save from the other disc no longer shows the insert-disc picture.

### Covenant Director's Cut fixes

- The ten new monsters' Library notes and descriptions now show in full, in cleaner English (#45).
- UnDub: English subtitles in cutscenes now show with the Japanese lines they translate.
- UnDub keeps the right sound wave bank for 009W08, and DC lines with a wavy dash no longer show a stray apostrophe.
- The caption that opens the Nahash temple now reads as English.
- These are made by the upgrader, so run the Director's Cut upgrade again to get them.

### For contributors

- AI Player groundwork in `tools/ai_player/`: a bridge plugin that lets a program on your PC watch a running game and hold controller 1, with a small command line. The grinder and playtester built on it come later. See its README.
- `scripts/quiet.ps1 verify` only passes when the gate reached its final pass line, and says which build folder the tests ran from.

### Covenant: 60 FPS no longer stops the game

- With **60 FPS gameplay (Beta)** on, Covenant could stop partway through play with "missing code at 0x00000002". A 60 FPS hook in the magic and item sequencer jumped to the wrong place and left the game's stack one step off, so a few calls later it ran into data. The hook never worked as meant, so taking it out changes nothing else: the game plays exactly as it did, minus the stop.
- The fix is in Covenant's game module, so it needs a rebuild: run the Director's Cut upgrade again, or rebuild Covenant from the setup menu. Quick Update alone keeps your old module.

### Covenant: faster at high resolutions

- Covenant does less texture work on the graphics card, up to about a quarter less GPU time per frame depending on the scene. On an RTX 2050 laptop one area went from 5.7 to 4.3 ms per frame, and two busier scenes saved about 1.5 ms each.
- When the resolution is held back to fit your graphics memory, the log now says so and names the low memory guard when that is the reason.

### Hardware GS: alpha test accuracy

- **Hardware GS (Beta):** when the alpha test fails and the game asks to keep the frame's alpha, failing pixels now leave that alpha alone, as the PS2 does. Before, they wrote their own. None of the scenes we checked show a difference, since they never read that alpha back, and speed is the same.

### For contributors: save state regression runner

- `scripts/state_regress.py` runs every save state of all four games with your own settings and compares pictures, sound and speed against a baseline: `record`, then `check` after a change. `--set key=value` runs with one setting changed. Baselines stay on your machine in `regress/`.

### Koudelka: item descriptions in the item list

- **Item Descriptions (Beta)** shows the highlighted item's description right next to the item list, in the field and in battle. Before, you only saw it after **Use -> Examine**.
- The text is read from your own disc and redrawn in a parchment box, so it stays in English.
- Off by default. Turn it on under **F1 -> Settings -> Controls** or on the launcher's **Gameplay & Audio** tab (Koudelka, with Beta on).

### Koudelka: the game tells you how to save

- **Save Point Hint (Beta)**: when the circled S banner shows up in a save room, a prompt at the bottom of the screen says "Press (button) to make a temporary save", with your key or your controller's own button.
- It stays up as long as the banner does, and stays out of the way of the main menu, the `F1` menu and photo mode.
- Off by default. Turn it on under **F1 -> Settings -> Controls** or on the launcher's **Gameplay & Audio** tab (Koudelka, with Beta on).
- The Koudelka QoL mod drops its old guessed save hint (it named the wrong button) and keeps the room indicator.

### Koudelka: GPU Thread for a much faster Turbo

- **GPU Thread (Beta)** does Koudelka's drawing on a second CPU core while the game runs on the first. The picture stays exactly the same.
- On a test laptop at 4x with model swaps loaded, the game ran about 1.9 times as fast with it on (measured without a window, so Turbo at Max is where you'll feel it).
- Off by default. Turn it on under **F1 -> Settings -> Graphics** or in the launcher's Settings (Koudelka, with Beta on). It switches itself off in co-op.

### Turbo speeds that mean what they say

- **Koudelka:** Turbo at **Max** is now unlimited. It used to run 4 frames and then wait for the screen, so with VSync on it topped out at 4 times your refresh rate. Now it runs as fast as your PC allows and shows a frame about 60 times a second.
- **Koudelka:** the fixed Turbo speeds (1.5x, 2x, 3x, 4x) are now timed by the clock, so 2x is 2x whatever your screen's refresh rate or VSync setting. Before, with VSync off they ran close to Max. If you want the fastest turbo, pick Max.
- Turbo never waits for VSync in Koudelka, so the picture can tear a little while it's on.
- **Shadow Hearts games:** Turbo at Max and the turbo on load screens now show a frame about 60 times a second, picked by the clock, instead of 1 frame in every 4.

### Koudelka: smoother room backgrounds when upscaled

- **Background Upscaling (Beta)** draws Koudelka's painted room backgrounds smoothly above 1x, instead of turning every one of their pixels into a big square. Characters, menus and text are not touched, and scenery that stands in front of the characters stays in front.
- It's off by default. Turn it on under **F1 -> Settings -> Graphics** or in the launcher's Settings (Koudelka, with Beta on). It needs the D3D11 renderer and does nothing at 1x.
- At 4x on an RTX 2050 laptop it costs about 0.9 ms per frame.

### Button icons for your controller

- **Button Icons (Beta)** shows your own controller's buttons in the `F1` menu, photo mode, the messages on screen, the card duel window and the launcher (card duels included), instead of keyboard keys and PlayStation names. There are sets for Xbox, PlayStation, Nintendo and generic controllers.
- It starts on **Auto**, which follows whatever you touched last, controller or keyboard. Like every Beta setting it only shows with Beta on. Change it under **F1 -> Settings -> Controls**, or in the launcher's Settings. If yours says Off from an earlier build, set it to Auto there.
- The hints in the `F1` menu and photo mode are now translated into all 10 languages, and the Turbo Speed row names the buttons you really have set.
- New `keys.ini` controller combos for quick save, quick load, photo mode and screenshots: `hotkey_quicksave_pad`, `hotkey_quickload_pad`, `hotkey_photo_pad` and `hotkey_screenshot_pad`. Photo mode and screenshot combos used to be read and then ignored. With Button Icons on, the `F1` menu shows your combo next to each of those rows.
- In Shadow Hearts, Covenant and From the New World, the "challenge to a card duel" hint now shows on screen, not just in the window title.

### Koudelka: the organ room black screen, and model swaps for Edward and James

- Fixed the black screen with the music still playing on disc 4, after a fight in the organ room, playing the organ and walking away. The game ran out of memory while it loaded the next view. Saves that are already stuck there load again.
- **Model swaps (Beta)** work for Edward and James too. They use a new catalog mod, `NFG-ModelOverhauls`, which replaces `KoudelkaModelSwap`: put your own `koudelka.glb`, `edward.glb` or `james.glb` in its `models` folder. The old mod keeps working if you have it.

### For mod makers: plugin API v2

- Native plugins can export `NocturneModInitV2` to hold controller port 1 for up to 10 seconds at a time, read what the player is pressing, and on Koudelka ask for small pictures of the game. v1 plugins keep working. It's off in online co-op. See the [modding guide](docs/MODDING_GUIDE.md#api-v2-the-controller-and-pictures).

### SSAO and SSGI work with the Hardware GS

- **Hardware GS (Beta):** SSAO and SSGI now use the depth of the scene you see. Before, with the Hardware GS on, they had no depth in Shadow Hearts and wrong depth in Covenant and From the New World, so they did nothing or shaded the wrong spots.
- The same effects are fixed on the compute renderer too. They used the depth of the next picture instead of the one on screen, skipped every other picture in Covenant, and had nothing to work with in Covenant scenes that clear the depth buffer before drawing the HUD, like battles.
- On an RTX 2050 laptop this costs about 0.1 ms per picture with the effects on, and nothing with them off.

### Hardware GS: HD packs, 2x MSAA and a one-click preset

- **HD texture packs (Beta)** show up with the Hardware GS on, drawn by the hardware renderer itself. Busy scenes are lighter too, about 2 ms a frame less on an RTX 2050 laptop.
- There is a **2x MSAA** choice between off and 4x. Graphics cards that can't do 2x use 4x.
- **NFG Hardware (4x)** is a new graphics preset (Beta) that turns on the Hardware GS with 4x MSAA and the settings that suit it. It takes effect on the next start.
- Fixed a Hardware GS crash in busy scenes, most likely after changing the resolution scale.
- **AI Upscale Texture Dumps** also checks the pictures already in your pack and redoes the wrong ones, keeping the old file as `.old`. Packs go in `texture_packs` and `video_packs`. Packs in the old mods folders still work.

### Achievements now come from RetroAchievements

- Achievements come from RetroAchievements (Beta, casual mode only, off in co-op). Log in once on the launcher's **RetroAchievements** page, then play. Our own 310 trophies are gone.
- Cosmetic mods (video, texture and model swaps, HUD scripts) don't pause achievements. Mods that change the game do, from the moment they change something, and `F1` shows which mod and why.
- If a game stops on its own, you get a message with what happened and where the log is, instead of the window just closing.

### Covenant: more of the Director's Cut, and no insert-disc screen

Already upgraded? Use **Re-run Director's Cut Upgrade** in the launcher to get these.

- The Sea of Woods can be reached: talk to Shintaro in the Forest of Wind to put it on the world map, and come back after clearing it for Yuri's Panda/Kappa.
- Four scenes the US release left out are in: Lucia and Veronica in Goreme, Anastasia's Fortune in Florence, the Currymen in Yokohama, and Joachim's story about Japan.
- With a Shadow Hearts save on Covenant's memory card, Jimote's treasure-chest game has a fourth round. Its prize gets you the Beautiful Fool dress from Pierre.
- The Deeper Neam floors use the Director's Cut's own trigger, camera and entry data.
- Library entries, attack names, profiles, Help pages, skills and item descriptions are filled in for the Director's Cut content, and Lenny is called Lenny everywhere.
- The UnDub has Japanese voices in the two cutscenes that stayed in English.
- The **Change Dress** page no longer locks up when you step back through the dresses.
- The upgrade checks your discs against known-good copies, checks every file it writes, and tells you which file is wrong.
- Covenant goes straight from disc 1 to disc 2, without the insert-disc screen.

### Koudelka: automatic disc changes, 3D photo camera, steadier models

- Koudelka changes discs by itself, also from a save state made on the insert-disc screen.
- The screen no longer goes black when the Charlotte fight starts on disc 3. Load a save from before the fight, since a state saved during the black screen is already broken.
- **Photo Mode (Beta)** has a free 3D camera: press `C` (Select on a controller) and fly around the frozen scene. Battles turn fully. In field rooms the painted background stays put.
- Characters wobble less with PGXP on. PGXP now always turns Seam Fill on (Direct3D 11, above 1x). The software renderer and 1x have no Seam Fill, so small polygons still wobble there.
- The Item Glow mod no longer lights up characters and enemies in battles. Some small room objects that aren't items may still glow. The durability mod shows the real numbers for the weapon each character has equipped.
- If you own the prototype disc, **Import Extras From Your Other Koudelka Discs** brings in its longer cut of the disc 3 Ogden movie, with an On/Off button.

### Memory Card Suite: copy and move saves between cards

- **Copy to...** and **Move to...** send a save straight to another card of the same game (Beta). Both cards are backed up first, and a move only removes the save once the copy reads back.
- A new card goes into Slot 1 when that slot is empty. Otherwise the launcher asks where to put it. A card that leaves its slot is never deleted.

### Stutter Log and HUD: better numbers

- The `F10` hitch count no longer climbs while the game window is unfocused, and the Stutter Log judges 30 FPS games like From the New World by their real frame rhythm.
- The Stutter Log says when a freeze came from the game reading a picture back from the graphics card, like the hitch when a fight starts in From the New World.

### Stutter Log: find out what each frame drop was

- **Stutter Log (Beta, PS2 games):** turn it on in the launcher's **Graphics** page (under the F10 HUD) or in **F1 -> Settings -> Graphics**, then just play. Every frame that comes late is written down with what held it up: the graphics card still busy, a Hardware GS shader being built, the game's drawing commands, the emulation itself, frame pacing, or a disc read. When you turn it off or close the game, a summary lands in the `stutter` folder next to your logs: average and 1% low frame rates, how even the frame pacing was (in play and in movies), the slow frames by cause and the worst 25. A CSV with every frame sits beside it. The newest 10 recordings are kept.
- Time with the quick menu open, fast forward, Turbo Load Screens or the Power-Save throttle (window in the background) is counted apart and never called a stutter.

### Memory card slot 2 works, and you can make your own cards

- Saving to memory card slot 2 no longer fails. Every game now has a second card in slot 2 (`memcard2.mcr` for Koudelka, `memcard2.ps2` for the PS2 games), with the same protections as the first: a backup before a damaged card is replaced, a fresh card beside one that can't be opened, and a lock so two windows can't write over each other's saves. Co-op still uses slot 1 only.
- Koudelka now locks its memory cards too, like the PS2 games already did. A second Koudelka window on the same card gets an empty slot instead of overwriting your saves.
- **Memory Card Suite (Beta):** a card bar at the top of **Launcher -> Saves -> NFG Memory Card Suite**. Make as many cards as you want and name them, copy a card before trying something risky, rename or delete your own cards (deleted cards go to the Recycle Bin), and pick which card goes in slot 1 and slot 2. The change applies the next time the game starts. Import, export and delete on that page work on the card shown in the bar.
- Importing a card or save, or deleting a save from a card, is refused while the game has that card open. The game would have written its own copy of the card back over the change on its next save.

### Koudelka keeps your saves safe when a file can't be read

- If `memcard.mcr` is there but can't be opened (another program has it open, a cloud folder hasn't downloaded it, or the permissions are wrong), Koudelka no longer writes a blank card over it. The card is left exactly as it is, the game saves to `memcard.fresh.mcr` next to it for that session, and a message at start says so. This is how the PS2 games already handled it.
- A save state that can't be loaded (cut short or from an incompatible build) no longer leaves the game half loaded. The game goes on where it was, and the message says the load failed instead of calling the slot empty.

### 4K Ultra no longer makes PS2 textures blocky

- The **4K Ultra** preset no longer turns on **Sharp-Bilinear 3D Textures**. That option snaps the games' own smooth textures to hard square texels, which is why characters, walls and floors looked pixelated with 4K Ultra. If you used 4K Ultra before, turn **Sharp-Bilinear 3D Textures** off on the launcher's **Post-FX & Upscaling** settings tab (or apply the preset again) and restart the game.
- **Capture Bug Snapshot** now lists Sharp 3D next to the other texture filter settings.

### Hardware GS fixes for Covenant and SH1, real Koudelka SPU, live resolution

- **Hardware GS (Beta):** Covenant's main character no longer flickers in one of the forest maps, and Johnny's knife shows up in an FTNW battle where it was missing. With MSAA on, Covenant no longer draws a dark block over the ground under the characters, FTNW loses a thin dark line along the top of the picture, and Judgment Ring Assist works in Shadow Hearts again. Battles no longer freeze for a few seconds the first time after an update, because the pipelines a game used are built in the background at start.
- **Shadow Hearts:** menu and dialogue text no longer drops lines from letters, at 1x or above. No more black lines between pre-rendered background tiles with the Hardware GS, and no black outlines around the bridge pillars and the shore with HD Crisp-AA. Turning on the Hardware Rasterizer no longer makes the train and water scenes crawl above 1x.
- **Koudelka:** the SPU now runs at its native 44.1 kHz with the hardware's Gaussian interpolation, pitch modulation, noise, and the reverb unit driven by the game's own preset, instead of a made-up echo. Old save states still load. The software renderer draws polygon edges like the original hardware, without one-pixel overlaps on characters and menus.
- **Live resolution:** changing the PS2 internal resolution in `F1` applies right away, up or down, instead of on the next start.
- **Arachnophobia Mode (Beta):** blurs spider enemies into a soft dark blob while everything else stays sharp. Covers the early Shadow Hearts spider so far. In **F1 -> Settings -> Graphics** and the launcher's PS2 settings.
- **Updates:** the Updates page says how many changes an update brings, with a "What's new" list when the window has room. Hover a change to read a short note on what it means for you. The pre-release notes on GitHub now list the commits since the last build. A pre-release zip no longer offers itself as an update, and the in-game build tag no longer shows a false MISMATCH warning.
- Some mice no longer make the launcher act like Up is held on a controller. The GitHub bug and playtest forms list every game again.

### Koudelka fixes, automatic HDR levels, texture dumping

- PGXP no longer opens holes in small meshes, like the background showing through Koudelka's face. Each screen corner now gets one position per frame, and polygons of 6 native pixels or less keep whole-pixel corners.
- Some of Koudelka's character models have tiny gaps between triangles. The PS1 never shows them at native resolution, but they show up as see-through spots when you upscale. The new **Seam Fill (Upscaled Models)** option (Beta, in **F1 -> Settings -> Graphics** or the launcher's Graphics settings) grows small solid triangles by 0.35 of a native pixel to cover them. It only works on the D3D11 renderer above 1x. It closes the gap when she faces the camera and most of the one when she turns sideways.
- **HDR Peak Brightness** and **HDR Paper White (UI)** now default to Auto, which uses the peak your display reports and the Windows SDR brightness slider. HDR no longer rebuilds its swapchain every frame after Windows refuses an HDR switch, and turning HDR on or off in Windows is picked up while the game runs.
- Turning Experimental / Beta off now actually stops Koudelka's mods, cheats and model swap.
- New Beta option **Dump Textures (GPU)** (**F1 -> Settings -> [BETA] HD Packs**, or **Runtime GPU Texture Dumping** in the launcher's HD Packs page) saves Koudelka's static textures to `games\koudelka\dumps\textures\`. It's the first step toward Koudelka HD packs. Loading packs back in isn't done yet.

### PS2 pacing and profiler fixes

**Turbo Load Screens** (Beta) only lifts the frame cap during long disc loads, so From the New World's in-game streaming no longer speeds up gameplay. The full `F10` overlay caches its panel backgrounds instead of redrawing them 5 times a second. `F10` now says when FSR applies to the whole screen outside FMVs, and shows **POWER-SAVE: 15 FPS (window not focused)** when the window is in the background. The build stamp is set at build time, so it no longer shows an old commit.

### Hardware PS2 renderer (NFG-HWGS, Beta)

An optional hardware renderer for the PS2 games, off by default (`NFG_HWGS=1` plus `NFG_HWGS_TAKEOVER=1`, or the launcher and `F1` controls with Beta on). It supports 1x and 4x MSAA, keeps GS memory in sync both ways (including the upper bits of `PSMCT24`), draws straight to the display, splits batches when the draw setup changes, builds its 36 blend and depth pipelines as they're needed, and falls back to `gs.wgsl` for anything it can't draw. Its numbers show up in `F10`.

### Separate launcher and game settings

The gear button at the bottom left now always opens the launcher's own settings, on the hub and on every game page. Each game page has its own **Game Settings** button, and a renderer and scale pill you can click.

### Better bug snapshots and a bigger `F10` profiler

**F1 -> Capture Bug Snapshot** now includes PS2 renderer internals (path, scale limits, per-pipeline dispatch counts), NFG-HWGS stats (how much it handled, why it fell back, sync counts, a VRAM estimate), active graphics flags and environment overrides, memory use, and the last 30 lines of the engine log.

The `F10` overlay (off, compact, full) now has:

- a 180-frame graph (3 seconds at 60 FPS) with jitter (p99 minus average) and a count of hitches over 25 ms in the last 10 seconds;
- a color-coded bottleneck readout (PACED, CPU-BOUND, GPU-BOUND, TURBO);
- VRAM used against budget;
- PS2 wait times, VU1 interpreter use, frame latency and which post effects are on;
- for Koudelka, the effective CPU speed, how much code runs recompiled, tearing status and model swap status.

### Faster PS2 post effects

HDR bloom now runs as a 5-pass blur at half, quarter and eighth resolution. SSAO and SSGI run in 2 passes at half resolution, respecting depth, and fall back to 1 pass when needed. Both cost less at 1440p and 4K and look cleaner.

### NFG names, the new Director's Cut format, and the Japanese Director's Cut

Our own components got NFG names (`NFG-PSXRecomp`, `NFG-PSXRuntime`, `engine\nfg_psx.exe`, `engine\nfg_ps2.exe`, `engine\nfg_texconv.exe`, NFG TexConv, NFG TurnSync, NFG Memory Card Suite). Quick Update renames the old `nocturne_*.exe` files for you.

The Covenant Director's Cut moved to a new format (`dc_pack_v2`). The DC files live in `games\sh2-covenant\dc_pack\` and are mounted over your untouched install. `game.dll` knows both `FIELD.BIN` checksums, so switching between dub and UnDub takes one click and no rebuild. Setup builds both editions.

Setup can now tell the two Japanese Director's Cut discs apart (both say `SLPS_732.14`) by the ISO9660 volume descriptor, so they install on their own. The launcher's build badge is now centered in the title bar.

### Card art packs and UI sounds

Card art packs can be `.nctp` files, `.zip` files or plain folders. Images are checked for the 5:8 tarot shape, artists are credited, and there's a one-click `.nctp` builder. The launcher and games now share the same small UI sound player (48 kHz).

### One-click bug reports

**F1 -> Capture Bug Snapshot** and the launcher's bug icon save your hardware, disc serials, settings, a screenshot and logs to `bug_reports\`. Your Windows username is replaced with `<USER>`, and no game files or saves are included. The report is copied to your clipboard, and a card gives you buttons to open the folder or the GitHub bug form.

### The Beta switch

Experimental / Beta is off by default. Until you turn it on, these stay hidden and off: PGXP, Seam Fill, HDR, the FMV enhancer, heavy post effects, 60 FPS, HD packs, cheats, turbo and ring auto-pause, co-op and gameplay mods.

### Sharper defaults and an Original Hardware preset (#21)

Forced bilinear 3D and real 16x anisotropic filtering are on for all four games (PS2 and Koudelka, including a fix to the filtering math for HD packs). New **Original Hardware** and **Reset Defaults** presets, master volume up to 200%, and upscaled HD FMVs keep their 4:3 shape. `hd_fmv` now defaults to off.

### Ultrawide, deinterlacing, battle transition and save state fixes (#20, #22, #28, #30)

- SH1's 2D rooms are pillarboxed correctly even with `hud_anchor = Off`.
- SH2 ultrawide no longer flickers text drawn in `PSMT8H`, `PSMT4HL` and `PSMT4HH`, and clipping bounds follow the HUD anchor.
- SH1 no longer shows seams in 2D water at 8K, and save states keep deinterlacing in sync.
- Koudelka's battle transitions draw correctly (tile-accurate 15-bit render targets, and the STP bit is kept on VRAM copies).
- Koudelka's PAL discs (`SLES-02897` to `32901`) get 50 Hz timing on their own.
- PS1 and PS2 now share one `F1` menu, and quick save and load can be bound to any key.

### PAL and Japanese discs, and xdelta patches (#28, #29)

All four games recognize NTSC-U, PAL and Japanese serials (`SLPS`/`SLPM`), including the standalone Japanese SH2 Director's Cut and fan-translated ISOs. PAL runs at 50 Hz (`--ntsc` overrides). Overlays for SH2 and SH3 are found at runtime. `--patch`, `--patch1` and `--patch2` apply xdelta patches.

### Updater and memory card fixes (#31)

Fixed the Quick Update "short" error from `df28933`. The updater can use a prebuilt engine when the only changes since it are docs, doesn't download twice when a game rebuild is needed, and offers a **Console Updater** button if Quick Update fails. Memory card recovery messages at boot stay up for 7 seconds, and **Launcher -> Saves** has an **Open Backups** button.

### Beta tooling (#5, #25, #26, #27)

- The PCSX2 `.dds` converter (`nfg_texconv`) gets file names and `DDSD_PITCH` right (#25).
- 60 FPS gameplay (Beta) for From the New World and Covenant, safe around FMVs (#27).
- HDR for Koudelka that doesn't break SDR (#5).
- Drop-in `.pnach` and GameShark `.txt` cheats (#26).
- The UI in 10 languages (`assets/lang/`, 1,190 keys).
- Co-op network fixes, and the 8-tab Mod Studio (`Launch Mod Studio.cmd`).

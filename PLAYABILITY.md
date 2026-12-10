# Playability Tracker

How far each game has been played through for real, from start to finish.

A milestone only gets `[x]` when a person plays through it cleanly with Experimental / Beta off (`experimental_beta = 0`): visuals, audio, controls, cutscenes, saving and loading all right, and no softlocks. Headless test runs and "it builds" don't count.

- `[ ]` not checked yet
- `[t]` currently being tested, in the process of being tested.
- `[~]` you can get through it, but there are known problems (listed in the notes)
- `[x]` played through cleanly, nothing blocking

## Koudelka (PS1, 4 discs, NTSC-U / PAL 50 Hz / NTSC-J)

Module: `games\koudelka\game.dll` (`SLUS-01051` to `01102`, PAL `SLES-02897` to `32901`, NTSC-J `SLPS-02460` to `02463`)

| Milestone | Status | Notes |
|---|---|---|
| Boot, Title Screen, New Game, Intro FMV | `[x]` | Tested, working. *Known issue*: small see-through spots on Koudelka's face above 1x. They're tiny gaps in the game's own mesh that the PS1 never shows at native resolution. The Beta Seam Fill option closes them when she faces the camera and shrinks them when she turns sideways, but a sliver is left there. |
| Disc 1: Nemeton Monastery opening to the first boss and save room | `[x]` | Tested, working. |
| Disc 1 to disc 2 swap | `[x]` | Tested, working. |
| Disc 2: mid-game exploration, battles, FMVs | `[x]` | Tested, working. |
| Disc 2 to disc 3 swap | `[x]` | Tested, working. |
| Disc 3: late monastery, cutscenes, battles | `[t]` | Fixed bug with battling Charlotte! |
| Disc 3 to disc 4 swap | `[t]` | Testing with current run. |
| Disc 4: final bosses, ending FMV, credits | `[ ]` | |
| Memory card save and load (`memcard.mcr`), save states | `[x]` | Both the memory card save, and the state save work as intended. |

## Shadow Hearts (PS2, 1 disc, NTSC-U / PAL)

Module: `games\sh1\game.dll` (`SLUS-20347`, `SLES-50677`, `SLES-50822`)

| Milestone | Status | Notes |
|---|---|---|
| Boot, title screen, intro FMV, train opening | `[x]` | Tested, working. |
| Asia: Zhaoyang Village, Shanghai, Dalian, Kowloon | `[t]` | Currently inside Zhaoyang Village |
| Europe: Rouen, Bistritz, Prague, London, Nemeton | `[ ]` | |
| Final area: last bosses, good and bad endings, credits | `[ ]` | |
| Memory card save and load (`memcard.ps2`), save states | `[x]` | Both the memory card save, and the state save work as intended. |

## Shadow Hearts: Covenant (PS2, 2 discs, NTSC-U / PAL)

Module: `games\sh2-covenant\game.dll` (`SLUS-21041` / `SLUS-21044`, `SLES-82030` / `SLES-82031`)

| Milestone | Status | Notes |
|---|---|---|
| Boot, title screen, intro FMV, Domremy opening | `[x]` | We've played up to the first battle. Confirmed working. |
| Disc 1: Europe (Paris, Wales, St. Petersburg, Florence and so on) | `[ ]` | Check `MWo3` overlay loading and the ring |
| Disc 1 to disc 2 swap | `[ ]` | |
| Disc 2: Japan (Yokohama, Inugami, Foreigners' Cemetery and so on) | `[ ]` | |
| Final dungeon (Astaroth / Float), ending FMV, credits | `[ ]` | |
| Memory card save and load (`memcard.ps2`), save states | `[x]` | Both the memory card save, and the state save work as intended. |
| Director's Cut upgrade, dub and UnDub (optional, Beta) | `[ ]` | Experimental. Signed off separately from the base US/PAL game. |

## Shadow Hearts: From the New World (PS2, 1 disc, NTSC-U / PAL)

Module: `games\sh3-ftnw\game.dll` (`SLUS-21326`, `SLES-54711`)

| Milestone | Status | Notes |
|---|---|---|
| Boot, title screen, intro FMV, New York opening | `[x]` | Tested, working. *Known issue*: Setting internal resolution above 2x results in FPS drop. |
| Early: Arkham, Chicago, Roswell, Grand Canyon | `[ ]` | Check `.CPX` overlay loading and Stock/Double |
| Middle: Las Vegas, Rio, Machu Picchu, Chichen Itza | `[ ]` | |
| Late: the Gate, final bosses, ending FMV, credits | `[ ]` | |
| Memory card save and load (`memcard.ps2`), save states | `[x]` | Both the memory card save, and the state save work as intended. |

## Sending a report

1. Play with **Experimental / Beta Features** off (the default), so the report is about the base game.
2. If you hit a bug, use **F1 -> Capture Bug Snapshot**. It saves a report and screenshot to `bug_reports\` (with your username scrubbed), copies the report to your clipboard, and gives you buttons to open the folder or the GitHub bug form.
3. If you got through a milestone cleanly, or just finished a session, fill in the [playtest report form](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/issues/new?template=playtest.yml). Include your build commit (shown in the launcher's **Updates** page), your GPU and Windows version, and your disc region. Or open a pull request that updates the row.

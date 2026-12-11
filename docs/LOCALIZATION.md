# Translating the UI

The launcher and the in-game menus load their text from UTF-8 JSON files in `assets/lang/`. There are 10 so far:

| File | Language |
|---|---|
| `en.json` | English (the reference) |
| `es.json` | Español |
| `it.json` | Italiano |
| `fr.json` | Français |
| `de.json` | Deutsch |
| `pt-BR.json` | Português (Brasil) |
| `ja.json` | 日本語 |
| `ru.json` | Русский |
| `ko.json` | 한국어 |
| `zh-CN.json` | 简体中文 |

Russian, Korean and Chinese are the newest and could use a native speaker's eye, but fixes to any of them are welcome. If a phrase reads stiff, a JRPG term is off, or a button label could be more natural, open a pull request against `assets/lang/<code>.json`.

You don't need to build anything. Drop a `<code>.json` into `assets/lang/`, then pick it with the flag button in the launcher's title bar (or restart). The launcher, the `F1` menu and the pop-ups all switch. Achievement names and descriptions come from RetroAchievements as they are, in English.

## Adding or editing a language

1. Copy [`assets/lang/en.json`](../assets/lang/en.json) to `assets/lang/<code>.json`.
2. Fill in `_meta`:

   ```json
   "_meta": {
     "code": "fr",
     "name": "French",
     "native_name": "Français",
     "author": "Your Name"
   }
   ```

3. Translate the values under `"strings"`. Keep every `{0}`, `{1}`, `{2}` placeholder, though you can move them around to fit your grammar. Anything you leave out falls back to English, so a partial translation still works. Trophy names and descriptions can be translated too, with `"ach.<id>.title"` and `"ach.<id>.desc"` (for example `"ach.curiosity_story_domremy.title"`).
4. Check it before opening the pull request:

   ```powershell
   tools\portable\python\python.exe scripts\check_lang.py --strict
   ```

## Fan-translated game discs

This is about the games themselves, not the UI. To play a fan translation (Spanish, French, Italian or others, as `.xdelta`, `.xdelta3` or `.vcdiff`):

- Give Setup an already patched `.iso` or `.chd`. For Koudelka, patch your `.bin`/`.cue` yourself first.
- Or give it your clean Redump ISO plus `--patch <file.xdelta>` (SH1, SH3) or `--patch1 <d1.xdelta> --patch2 <d2.xdelta>` (Covenant). Nocturne patches a temporary copy, unpacks and checks it, then deletes the copy. Your original ISO isn't changed.

PS2 PAL discs (`SLES_*`) run at 50 Hz by default; `--ntsc` forces 60 Hz if the patch needs it. Mods that use NTSC-U memory addresses stay off on PAL and relocated discs, and RetroAchievements won't recognise a patched disc.

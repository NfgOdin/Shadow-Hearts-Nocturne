# Community Localization Guide (`assets/lang/*.json`)

Shadow Hearts: Nocturne loads UI translations dynamically from plain UTF-8 JSON files in `assets/lang/`. Currently bundled (**10 languages**):

- **English** (`en.json`) — Primary reference
- **Spanish** (`es.json`) — Español
- **Italian** (`it.json`) — Italiano
- **French** (`fr.json`) — Français
- **German** (`de.json`) — Deutsch
- **Brazilian Portuguese** (`pt-BR.json`) — Português (Brasil)
- **Japanese** (`ja.json`) — 日本語
- **Russian** (`ru.json`) — Русский *(community-improvable — native speaker PRs welcome!)*
- **Korean** (`ko.json`) — 한국어 *(community-improvable — native speaker PRs welcome!)*
- **Simplified Chinese** (`zh-CN.json`) — 简体中文 *(community-improvable — native speaker PRs welcome!)*

> [!TIP]
> **Community Translation Polishing Welcome!**
> Our newer packs (**Russian**, **Korean**, and **Simplified Chinese** — as well as any other pack) are marked **community-improvable**. If you're a native speaker and spot stiff phrasing, awkward JRPG terminology, or button labels that could read more naturally, please open a Pull Request editing `assets/lang/<code>.json`!

No C++ compiler or rebuild is needed — drop a `<lang>.json` file into `assets/lang/`, click the **Flag** icon in the Launcher titlebar (or restart), and both the Gothic Launcher and the in-game `F1` Quick Menu / Achievement Toasts switch immediately.

## Adding or Editing a Language Pack

1. Copy [`assets/lang/en.json`](../assets/lang/en.json) to `assets/lang/<code>.json` (for example `fr.json`, `de.json`, `pt-br.json`, or `ja.json`).
2. Update `_meta`:
   ```json
   "_meta": {
     "code": "fr",
     "name": "French",
     "native_name": "Français",
     "author": "Your Name"
   }
   ```
3. Translate the values inside `"strings"`:
   - Keep all `{0}`, `{1}`, `{2}` placeholders intact (you may reorder them to fit your language's grammar).
   - Missing keys automatically fall back to English, so partial translations fall back gracefully instead of showing blank buttons.
   - Achievement titles and descriptions can also be translated by ID using `"ach.<id>.title"` and `"ach.<id>.desc"` (for example `"ach.curiosity_story_domremy.title"`).
4. Validate your pack before opening a Pull Request:
   ```powershell
   tools\portable\python\python.exe scripts\check_lang.py --strict
   ```

## Fan-Translated PS2/PS1 Game Discs

To play a fan-translated ISO (such as Spanish/French/Italian `.xdelta` / `.xdelta3` / `.vcdiff` patches on NTSC-U or PAL discs):
- Pass a pre-patched `.iso`/`.chd` directly to Setup or the game builders (for Koudelka PS1, pre-patch your `.bin`/`.cue` externally first), **or**
- Pass your clean Redump ISO alongside `--patch <file.xdelta>` (SH1 / SH3) or `--patch1 <d1.xdelta> --patch2 <d2.xdelta>` (SH2: Covenant). Nocturne applies `xdelta3` to a temporary ISO, unpacks and verifies it, and deletes the temporary copy without modifying your original ISO.
- PS2 PAL discs (`SLES_*`) automatically default to 50 Hz pacing (`--ntsc` overrides for 60 Hz patches). Note that NTSC-U RAM-address achievements and gameplay mods remain dormant on PAL/relocated binaries.

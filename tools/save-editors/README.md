# Nocturne Save Editor

Memory-card save editors for **Koudelka** and the three **Shadow Hearts** games, built for
[Shadow Hearts Nocturne](https://github.com/NfgOdin/Shadow-Hearts-Nocturne). Everything runs in a single
offline HTML page: no install, no server, nothing uploaded anywhere.

| Game | Serial | Card | What you can edit |
|---|---|---|---|
| Koudelka | SLUS-01051 | PS1 `.mcr` (128 KB) | Weapons, armour, accessories, items and ammunition (add, remove, quantity, rounds, durability, stat bonuses); character level, EXP, HP, MP, stats and weapon skills |
| Shadow Hearts | SLUS-20347 | PS2 `.ps2` (8 MB) | Cash, items (62), equipment/accessories (64), weapons (48), armour (24); character level, EXP, HP, MP, SP and stats |
| Shadow Hearts: Covenant | SLUS-21041 | PS2 `.ps2` | Cash, items (42), weapons (84), armour (34), accessories (80); character level, EXP, HP, MP, SP and stats |
| Shadow Hearts: From the New World | SLUS-21326 | PS2 `.ps2` | Cash, items (37), weapons (51), armour (19), accessories (69); character level, EXP, HP, MP, SP and stats |

Key (story) items are never added or removed, so the story can't be broken by accident.

### Characters tab

Every editor has a **Characters** tab. Each character shows Level, EXP, HP, MP (and SP in the Shadow Hearts games) and
their stats; Koudelka also shows weapon-skill experience. Setting HP, MP or SP sets both the maximum and the current
value. **Max** (per character) and **Max everyone** only ever raise values (Shadow Hearts games: HP/MP 999, SP and stats
99; Koudelka: HP/MP 9,999, stats 99, weapon skills 999) and leave Level and EXP alone. Changing Level does not hand out
the stat gains of levelling up, so set the stats you want directly. In Covenant a character is listed once their record
exists in the save (it stays empty until they join).

## Files

| File | Purpose |
|---|---|
| `nocturne_save_editor.html` | The all-in-one app (all four editors in tabs). This is the one to use. |
| `koudelka.html`, `sh1.html`, `sh2.html`, `sh3.html` | The same editors as standalone pages (export a copy of the card). |

## No game data included

These pages contain no data from the games: no item tables, binaries or other disc files. Only save-file offsets and
item names are written into the code.

The one file that comes from a disc is Koudelka's item table, `ITMTBL.ITM`, which the Koudelka editor needs to **add**
new items (everything else works without it). It is read at run time from your own copy of the game and kept only in
memory:

* the all-in-one app finds it by itself when you open your games folder
  (`games\koudelka\disc_files\shared\MENU\ITEMS\ITMTBL.ITM` in a Nocturne install);
* otherwise click **Load ITMTBL.ITM…** on the Koudelka editor's *Add item* tab and pick it from your extracted disc files.

## Using the all-in-one app

In the Nocturne launcher, click the **Save Editor** button (memory-card icon) in the bottom row of the timeline screen.
Or open `nocturne_save_editor.html` yourself in Microsoft Edge or Google Chrome.

### Option 1 – edit your games folder in place (recommended for Nocturne)

1. **Close the game first.**
2. Click **Open games folder** and choose `…\Shadow Hearts\games` (or a single game's folder such as `sh2-covenant`).
3. Each tab is tied to that game's own card: `koudelka\memcard.mcr`, `sh1\memcard.ps2`, `sh2-covenant\memcard.ps2`,
   `sh3-ftnw\memcard.ps2`. The line under the tabs always says which save you are editing.
4. Make changes, click **Apply changes to card**, then **Save to game folder**.

Saving:

* copies the current card to `memcard.ps2.bak-<date>-<time>` next to it and verifies the copy before touching the card;
* refuses to save while the game is running (Nocturne creates `memcard.ps2.lock`);
* refuses if the card changed on disk since it was opened (for example the game saved in the meantime);
* reads the card back after writing to confirm it.

**Reopen** brings the same folder back next time with one click.

### Option 2 – open a single card file

Click **Open card file** (or drop a card onto the page). A card is only accepted by a game whose save is on it; if a card
holds several games you are asked which one to edit. **Download edited card** saves a copy such as
`memcard_SH2_edited.ps2` to your Downloads folder and leaves the original untouched.

## Emulator saves

The editors work on standard memory-card **image files**, so they are not limited to Nocturne:

| Works | Does not work (convert first) |
|---|---|
| PCSX2 / AetherSX2 / NetherSX2 `.ps2` cards (8 MB, with or without ECC) | PCSX2 *folder* memory cards |
| Raw 8 MB PS2 card dumps (`.bin`, `.mcd`) | Single-save exports: `.max`, `.psu`, `.cbs`, `.sps`, `.xps` |
| PS1 raw 128 KB cards: DuckStation / ePSXe / Mednafen `.mcr`, `.mcd`, `.mc` | PS1 cards with headers: `.gme`, `.vgs`, `.vmp`, `.psv` |

Close the emulator before saving: PCSX2 keeps the card open while running and may overwrite your changes.

## Notes on the save formats

Offsets are inside each game's save file (not the card image). Every edit rewrites the save's checksum(s) and the PS2
card's ECC for the pages that changed; nothing else on the card is modified.

**Shadow Hearts** – 8,192-byte save, checksum at `0x1FFC` = byte sum of `0x0000–0x1FFB`. Cash `0x08`.
Weapons `0x81` (48), armour `0xB2` (24), equipment/accessories `0xCE` (64), items `0x10F–0x14B` plus Tent at `0x14D`
(bytes `0x10E` and `0x14C` are not item slots). Characters: 0x50-byte records from `0x280` (Yuri, Alice, Zhuzhen,
Margarete, Keith, Halley, guest): level `+0x03`, current HP/MP/SP `+0x06/+0x08/+0x0A`, EXP `+0x0C` (32-bit), STR VIT AGL
INT POW LCK `+0x10`, maximum HP/MP/SP `+0x20/+0x22/+0x24`; the save also keeps copies of the stats at `+0x3A` and of the
maximums at `+0x40`, and the editor writes those too.

**Shadow Hearts: Covenant** – 12,332-byte save, checksum at `0x0000` = byte sum of `0x0004–end`. Items `0x0CEC` (42),
weapons `0x0D5C` (84), armour `0x0DBC` (34), accessories `0x0DEC` (80); the save keeps a second copy of the inventory
`0x200` bytes earlier and both are written. Cash at `0x2C30` and `0x2C34` (both written). Characters: 0xC0-byte records from `0x006C` (Yuri, Blanca, Gepetto, Lucia,
Anastasia, Karin, Joachim, Kurando, Ouka, Hien, Raiden, Nicolai, Rene, Veronica): level `+0x03`, max/current HP
`+0x1C/+0x1E`, max/current MP `+0x20/+0x22`, max/current SP `+0x24/+0x25`, STR VIT INT POW AGL LUC DCP `+0x26`,
EXP `+0x3C` (32-bit).

**Shadow Hearts: From the New World** – 16,720-byte save. After a 32-byte header the data is scrambled in 16-byte
blocks by nibble swaps chosen by an 8-byte key stored at `0x08` (the game's own routine is its own inverse). Three
checksums: `0x18` = byte sum of the unscrambled data from `0x20`, `0x04` = byte sum of the first 224 scrambled bytes,
`0x00` = byte sum of everything from `0x04`. Unscrambled: cash `0xD54`, items `0x110C` (37), weapons `0x117C` (51),
armour `0x11DC` (19), accessories `0x120C` (69). Characters: 0x84-byte records from `0xD70` (Johnny, Shania, Natan,
Frank, Mao, Hilda, Ricardo): level `+0x03`, max/current HP `+0x1C/+0x1E`, max/current MP `+0x20/+0x22`, max/current SP
`+0x24/+0x25`, STR VIT INT POW AGL LUC `+0x28`, EXP `+0x58` (32-bit).

**Koudelka** – each save block holds 48 inventory records of `0x70` bytes from `+0x200` (category `+0x18`, item ID
`+0x1B`, name `+0x1C`, equipped `+0x1A`, amount `+0x68`, maximum `+0x69`). New records are built from the game's own
item table (`ITMTBL.ITM`), read from the player's disc files at run time (see below). Characters: three 0x60-byte records at block `+0x1A80` (Koudelka, Edward, James):
current/max HP `+0x04/+0x06`, current/max MP `+0x08/+0x0A`, STR VIT DEX AGL INT PIE MND LUC `+0x0C`, level `+0x20`,
EXP `+0x24` (32-bit), weapon-skill experience `+0x28` (Fist, Club, Knife, Sabre, two-handed sword, Axe, Spear, Bowgun,
Rifle, Handgun; 16-bit each).

Equipped gear is not counted in the Shadow Hearts inventory arrays: equipping something lowers its count by one.

## How the layouts were found

* Inventory and cash addresses for Covenant and From the New World come from the public CodeBreaker codes on
  [almarsguides.com](https://almarsguides.com/retro/walkthroughs/ps2/games/shadowheartscovenant/codebreaker/),
  decrypted with the CodeBreaker v7 algorithm (as implemented in the
  [`codebreaker`](https://docs.rs/codebreaker) crate); RAM `0x100DEC` = Covenant save `0x0CEC`, RAM `0x100000` = the
  From the New World save buffer.
* The From the New World scramble and checksums were read from the game executable (`SLUS_213.26`).
* Shadow Hearts item slots come from the decrypted item codes; weapons and armour were confirmed by comparing a card
  before and after in-game changes. Its character records come from the unencrypted CodeBreaker character codes on
  [European CodeBase](https://www.european-codebase.de/daten.php?act=detail1&id=13275&system=ps2) (RAM `0x100000` =
  save `0x0000`), checked against an early save and a clear-data save.
* Covenant and From the New World character records come from the per-character CodeBreaker codes on almarsguides.com
  (decrypted the same way); From the New World's were checked against an early save and a level 50–62 save.
* Koudelka's character records were matched against the GameShark character codes on almarsguides.com (same field order)
  and against an early save, where each character's starting stats line up.
* Every layout was checked against real saves, and each editor was tested by round-tripping cards (an unedited export
  is byte-identical; edited exports pass every checksum and ECC check).

## Status

* Shadow Hearts weapons and armour: confirmed in game.
* Everything else, including the Characters tab: verified against saves and the game's own checksums, but please report
  anything that doesn't show up in game. Keep the backups until you are happy.

# AI Player (Beta)

A program on your own PC that can watch a running Nocturne game and hold controller 1. It is meant for grinding and
for testing whether a game plays start to finish. Koudelka first; the PS2 games can take controller input but don't
give pictures yet.

Right now there is the bridge plugin, its protocol, a small command line and auto-battle for Koudelka. The walking
grinder and the playtester come next.

## Parts

- `bridge/ai_bridge.cpp`: a native plugin (API v2, `sdk/nocturne_mod_api.h`). Built by the CMake target
  `nocturne_ai_bridge`, which lays out a ready mod folder at `build/<dir>/ai_player_game/mods/NFG-AIPlayer/`.
- `mod/mod.json`: the mod's description. Off by default.
- `ai_player/`: the Python side. Standard library only, Python 3.11 or newer.

## Setup

On the nightly channel, install "AI Player Bridge [BETA]" from the launcher's Mod Catalog. The nightly download carries
the built bridge in `engine\plugins` and this program in `tools\ai_player`, so nothing needs building; run the
commands below from the install folder. From a source checkout, build and install it instead:

```powershell
tools\portable\ninja\ninja.exe -C build\engine nocturne_ai_bridge
tools\ai_player\ai_player.cmd install
```

Then turn on "AI Player Bridge [BETA]" in the launcher's Mods page and set `allow_native_plugins = 1` in that game's
`keys.ini`. `ai_player.cmd` uses the repo's portable Python, or `python` from PATH.

## Commands

Start Koudelka from the launcher, then from the repo root:

| Command | What it does |
|---|---|
| `tools\ai_player\ai_player.cmd status` | Shows whether the game is connected, and the room, scene, HP and MP |
| `tools\ai_player\ai_player.cmd watch` | Prints room, scene, HP and MP whenever they change. Read only. Ctrl+C stops it |
| `tools\ai_player\ai_player.cmd press cross` | Taps cross. Several buttons are pressed together. `--hold 60` holds for 60 frames, `--times 3` repeats |
| `tools\ai_player\ai_player.cmd picture` | Saves a 512x384 PNG to `%LOCALAPPDATA%\NocturneAIPlayer\pictures`. Refused during movies and unknown screens |
| `tools\ai_player\ai_player.cmd roles` | Shows or sets the party roles for auto-battle (tank, fighter, healer, mage), e.g. `roles james=healer` |
| `tools\ai_player\ai_player.cmd board` | Prints the battle board chess style: files a to e left to right, ranks 1 (your home row) to 7 (the enemies'), and each unit's square and HP |
| `tools\ai_player\ai_player.cmd battle` | Auto-battle: you walk around, it fights each battle that starts. `--min-hp 25` stops when anyone is under 25% HP, `--battles 10` stops after 10 |

All of them take `--game-dir` before the command (default: `games\koudelka` in this repo). Buttons: cross, circle,
square, triangle, l1, r1, l2, r2, select, start, up, down, left, right. If the game window pauses when it loses focus,
commands wait and then say the game isn't running frames.

There is no model yet, and nothing walks for you; these commands are the base that will stand on.

### Battle board (Beta)

Units sit in a list at 0x800AFA58 (three enemy slots, then Koudelka, Edward, James), and each unit's model holds its
world position; one square is 2400 units. Measured: seven rows, rank 1 your home row and rank 7 the enemies'.

The rest comes from the game's printed strategy guide and isn't measured yet: five columns (a to e), a move of up to
three squares that can't pass through anyone, and no unit may step into a row the other side holds with a conscious
unit (a knocked out character stops holding it). Melee reaches the eight squares around, diagonals too, except spears;
firearms need ammunition and a clear line of fire. The guide calls the field six deep; the game shows seven.

`board` marks knocked out units in lower case and lists who is in melee reach of whom.

### Auto-battle (Beta)

Each character plays a role. Set them once and they're kept (in `mods\NFG-AIPlayer\ai_memory.json` in the game
folder):

```powershell
tools\ai_player\ai_player.cmd roles koudelka=mage edward=tank james=healer
```

| Role | Where it stands | What it does |
|---|---|---|
| `tank` | Walks up first, in front of the back line | Attacks |
| `fighter` | Walks up to the nearest enemy | Attacks |
| `healer` | Stays back, walks toward a hurt ally if it's out of range | Revives, heals whoever is under 60%, casts damage spells while it has more than half its MP |
| `mage` | Stays back | Casts damage spells |

The defaults are Koudelka mage, Edward tank and James healer. Anyone heals an ally under 30% HP when they have the MP.
`roles` with nothing after it shows the current ones and what has been learned.

It adapts. After each spell lands (spells take effect just before the caster's next turn) and after each attack, it
compares the target's HP. Anything that healed an enemy (Flare heals the fire spiders on the player's slot 8, for
example) is never used on that kind of enemy again; a character whose attack heals one leaves it alone. Spells nobody
has tried on a kind get tried once, then the one that did the most damage for its MP wins. Enemy kinds are told apart
by their max HP for now. `roles --forget` clears what it learned.

It confirms the victory and level-up screens, then waits for the next battle. It never uses items or changes
equipment. It stops and lets go when someone drops under `--min-hp` and nobody has the MP to heal, when a story scene
or movie starts, or when a screen it doesn't know stays up. Touch the controller during a battle and that battle is
yours; it picks up again at the next one. It reads your Config: confirm is the Look/Open button and cancel is
Run/Close.

How it plays the menus: each opening of the command menu, the Action list and the Magic list is a list widget found by
its shape (handler 0x80014450, item count, the cursor stored twice). Whose turn it is comes from 0x800B4D5C once the
menu has focus. In Move mode, up walks toward the enemies, down away, left and right along the row. In target select
the cursor starts on the caster and jumps unit to unit; its square is at 0x801FEC64. A spell that is greyed out or a
target out of range is backed out of and something else is chosen. An attack with nothing in reach leaves a lone
target box that confirm won't take; it cancels that after 8 seconds and waits that turn.

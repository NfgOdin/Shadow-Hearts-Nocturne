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
| `healer` | Stays back, walks toward a hurt ally if it's out of range | Revives, heals whoever is under 60%, cures poison, casts damage spells while it has more than half its MP |
| `mage` | Stays back | Casts damage spells |

The defaults are Koudelka mage, Edward tank and James healer.

Items: anyone gives an ally under 30% HP a High Potion (or a Potion) at once, since items work right away and Heal
only lands at the caster's next turn; with none in the bag they cast Heal if they can. A healer with no MP heals with
potions, and once nobody needs healing it cures poison with an Antidote (or a Panacea). A mage too low on MP for a
spell drinks a High Listel (or a Listel). Items it finds the bag has none of aren't looked for again that battle.
`roles` with nothing after it shows the current ones and what has been learned.

It adapts. After each spell lands (spells take effect just before the caster's next turn) and after each attack, it
compares the target's HP. Anything that healed an enemy (Flare heals the fire spiders on the player's slot 8, for
example) is never used on that kind of enemy again; a character whose attack heals one leaves it alone. Spells nobody
has tried on a kind get tried once, then the one that did the most damage for its MP wins. Enemy kinds are told apart
by their max HP and MP for now. `roles --forget` clears what it learned.

With more than one enemy in melee reach, an attack goes to the weakest of them (the target cursor is steered there),
so enemies leave the fight sooner.

It confirms the victory screens and takes the items on the "You got items!" screen, then waits for the next battle.
If that screen won't close (a full bag, say) it hands over to you. On a level-up it presses nothing: the bonus points
are yours to spend. Spend them, press OK, and it carries on. It never changes equipment. It stops and lets go when someone drops under `--min-hp` and nobody has the MP to heal or a potion left, when a story scene
or movie starts, or when a screen it doesn't know stays up. Touch the controller during a battle and that battle is
yours; it picks up again at the next one. It reads your Config: confirm is the Look/Open button and cancel is
Run/Close.

How it plays the menus: each opening of the command menu, the Action list and the Magic list is a list widget found by
its shape (handler 0x80014450, item count, the cursor stored twice). Whose turn it is comes from 0x800B4D5C once the
menu has focus. In Move mode, up walks toward the enemies, down away, left and right along the row. In target select
the cursor starts on the caster and jumps unit to unit; its square is at 0x801FEC64. A spell that is greyed out or a
target out of range is backed out of and something else is chosen. An attack with nothing in reach leaves a lone
target box that confirm won't take; it cancels that after 8 seconds and waits that turn.

Koudelka state comes from the GameManager party table. HP, MP and level (u8 at actor +0x477) are checked on the
player's disc 4 saves against the in-game menu.

## What it can and can't do

- It reads game memory. It can't write it: there is no command for that.
- It holds controller 1 in steps of 1 to 600 frames. Every frame it renews a 2 frame hold, so if the plugin or the
  program stops for any reason, the buttons let go right away.
- **Touch your controller (or a key mapped to it) and you have it back.** The program is locked out until it sends
  `resume`. Closing the program also lets go.
- It is off in online co-op. Achievements pause while it is loaded, like any native plugin.
- It listens on 127.0.0.1 only, and only talks after the random token from `bridge.json`.

## Protocol 1

`bridge.json` appears in the mod folder while the game runs and is deleted when it closes:
`{"port": 51234, "token": "<64 hex digits>", "pid": 1234, "game": "koudelka"}`.

Connect over TCP to `127.0.0.1:<port>`. One client at a time. Send one ASCII line per request, ending in `\n`, at
most 8 KB. Each answer is one line of JSON and then exactly `bytes` raw bytes. Every answer has `ok` and, after the
greeting, `frame`: the game frame it was served on. A refusal is `{"ok": false, "error": "..."}`.

Requests are served between game frames, on the game's own thread. A request waits up to 5 seconds for a frame (60
for `wait`); while the game is paused, minimized or in the F1 menu, it times out with "the game is not running frames".

| Request | Answer adds | Notes |
|---|---|---|
| `hello <token>` | `protocol`, `game`, `ram_size`, `lockstep` | Must come first. Anything else closes the connection. |
| `status` | `pad_frames_left`, `player_buttons`, `player_took_over` | |
| `read <addr> <len> ...` | the bytes, areas back to back | Decimal numbers. Up to 256 areas, 1 MB in all, all from one frame. Addresses are masked to the memory size, so PS1 `0x80xxxxxx` addresses work. |
| `pad <buttons> <lx> <ly> <rx> <ry> <frames>,...` | | Replaces whatever was queued. Up to 64 steps, 1 to 600 frames each. Buttons are the `NOCTURNE_PAD_*` bits, sticks 0 to 255 with 128 in the middle. Refused after a takeover. |
| `wait` | `player_took_over` | Answers when the queue is empty. |
| `release` | | Drops the queue and lets go now. |
| `resume` | | Ends a takeover. |
| `picture <w> <h>` | `picture_frame`, `width`, `height`, RGBA rows top first | Fits a 4:3 box inside w x h (32 to 1024). At most two a second; asking sooner waits. Koudelka only. |

Button bits: cross 1, circle 2, square 4, triangle 8, L1 16, R1 32, L2 64, R2 128, select 256, start 512, up 1024,
down 2048, left 4096, right 8192.

## Tests

`nocturne_ai_bridge_test` loads the real plugin through the mod engine, runs frames and talks to it over the socket
(handshake, reads, steps, takeover, letting go on disconnect). It is part of `scripts/verify_all.ps1`.

Headless runs can set `NOCTURNE_AI_LOCKSTEP=1`: the game then waits between frames until the program says what to
press, so a test script never misses a frame. Never use it in a normal game window.

## Rules

- Walkthroughs, pictures and logs stay on your PC unless you point the program at a cloud model yourself.
- Don't send pictures of movies, and never of Koudelka's opening movie.

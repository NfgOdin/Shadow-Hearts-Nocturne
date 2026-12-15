# Modding Guide

How to make mods for Nocturne. Everything here works for all four games unless it says otherwise:

| Game | Folder name |
|---|---|
| Koudelka (PS1, 4 discs) | `koudelka` |
| Shadow Hearts (PS2) | `sh1` |
| Shadow Hearts: Covenant (PS2) | `sh2-covenant` |
| Shadow Hearts: From the New World (PS2) | `sh3-ftnw` |

The mod engine and Mod Studio are beta. See the [Mod Studio README](../tools/mod_studio/README.md) for what's realistic to mod.

## Getting started

Players install `.nocturne-mod` files from the launcher (**Mods & Packs**) and turn them on in game under **F1 -> [BETA] Gameplay Mods**. If you want to make one:

1. Run `Launch Mod Studio.cmd` in your Nocturne folder.
2. Pick a game and start from a preset or from scratch.
3. Press `Ctrl+S` (or **Save & Install**). Your mod is written to `games/<slug>/mods/<YourMod>/`.
4. Click **Launch Game (--mod-dev)** to test with the developer tools on:
   - Saving a `.lua`, `.pnach`, `mod.json` or `mod_config.ini` reloads it within about half a second.
   - `F9` reloads every active mod.
   - `F10` opens the mod inspector: money, battle wins, ring stats and streaks, party HP/MP/level, conflicts, and everything your scripts `log()` (also written to `games/<slug>/mods.log`).

The developer tools (`--mod-dev`, or `mod_dev_mode = 1`) and native plugins (`allow_native_plugins = 1`) are off by default, so players never see dev overlays or run native code they didn't ask for.

## What a mod looks like

A mod lives in `games/<slug>/mods/<ModFolder>/` for one game, or in `games/shared/mods/<ModFolder>/` to share it between games.

```text
MyCustomMod/
├── mod.json          name, author, version, game, coop_safe, category, optional settings
├── mod_config.ini    the player's setting overrides
├── mod_state.ini     saved data (save_get / save_set)
├── files/            replaces disc files (PS2 and Koudelka; the mod highest in the list wins;
│                     replaced PS1 .STR files get their MSF headers fixed for you)
├── textures/         HD texture PNGs (PS2)
├── video/            HD MP4 cutscenes (PS2: <16hex>.mp4; Koudelka: <stem>/<iso_path>/disc<N>/<stem>.mp4)
├── models/           glTF 2.0 .glb character models (Koudelka, D3D11: koudelka.glb, edward.glb, james.glb)
├── audio/            .wav files for play_sfx()
├── patches/
│   └── custom.pnach  memory and code patches
├── scripts/
│   └── main.lua      Lua 5.4.7 scripts
└── plugins/          native C++ plugins (opt-in)
    └── my_plugin.dll
```

Shared mods pick their games with the `"game"` field in `mod.json`: `"all"` or `"shared"` for all four, `"all_ps2"` for SH1, SH2 and SH3, or a comma-separated list. Each game still has its own on/off switch in `games/<slug>/keys.ini`, its own settings in `games/<slug>/mods_config/<ModFolder>.ini`, and its own saved data in `<ModFolder>.state.ini`.

### Co-op

A mod that only draws things (no `files/`, `patches/` or `plugins/`) can set `"coop_safe": true`. It then stays on in co-op even if your partner doesn't have it. Everything else is `"coop_safe": false` by default: host and guest compare their mod lists, and if they don't match, those mods are paused so the game doesn't desync.

### The catalog

Mods listed in `assets/mods/catalog.json` show up in the launcher's catalog (**Mods & Packs**, needs Beta on) and install or update in one click. It works offline too.

### `mod.json` and settings

Players can change a mod's `"settings"` in the launcher or in game (**F1 -> [BETA] Gameplay Mods**). Setting types are `"bool"`, `"int"`, `"float"`, `"choice"` (with `"options": [...]`) and `"hotkey"` (a number-row key `"1"` to `"9"`, `"0"`, or `"*"`).

```json
{
  "id": "crimson_bounty",
  "name": "Crimson Ring Bounty",
  "version": "1.0.0",
  "author": "YourName",
  "game": "sh2-covenant",
  "description": "Pays out money for Perfect rings, more for longer streaks, and pins the streak on the HUD.",
  "settings": [
    {
      "key": "enabled_bonus",
      "label": "Enable Cash Bonus",
      "description": "Pay a bonus for Perfect rings",
      "type": "bool",
      "default": 1
    },
    {
      "key": "bounty_mult",
      "label": "Bounty Multiplier",
      "description": "Money multiplier per streak level",
      "type": "int",
      "default": 1,
      "min": 1,
      "max": 5,
      "step": 1
    },
    {
      "key": "glow_color",
      "label": "Glow Color",
      "description": "Color for the HUD and glow effects",
      "type": "choice",
      "options": ["Gold", "Cyan", "Crimson"],
      "default": "Gold"
    },
    {
      "key": "toggle_key",
      "label": "Toggle Hotkey",
      "description": "Key that turns the mod on and off in game",
      "type": "hotkey",
      "default": "*"
    }
  ]
}
```

### Load order and conflicts

Mods load in the order of `active_mods` in `games/<slug>/keys.ini`, for example `ModA,ModB,!DisabledMod`. When two mods replace the same file, texture or video, the one higher in the list wins. Mod Studio's **Conflicts & Dev Tools** tab and the in-game `F10` inspector show what overlaps, including `.pnach` addresses.

### Dumping Koudelka's textures (Beta)

Koudelka can dump its textures so you can upscale them. Loading them back in isn't done yet. With Beta on, use **F1 -> Settings -> [BETA] HD Packs -> Dump Textures (GPU)**, the launcher's **Runtime GPU Texture Dumping** switch, or `tex_dump = on` in `games/koudelka/keys.ini`. Textures go to `games/koudelka/dumps/textures/world_3d/` if they were first drawn on a 3D polygon, or `ui_2d/` if first drawn as a 2D sprite (that includes the 16x16 room background tiles).

- Each dump is one 64x256 block of VRAM (one texture page column) decoded with one palette: 256x256 for 4-bit, 128x256 for 8-bit, 64x256 for 15-bit. A block shared by several textures is dumped once per palette, so the parts that use a different palette come out in the wrong colors.
- Names look like `<tex_hash>_<clut_hash>_<w>x<h>.png`, the same pattern as the PS2 dumps. `tex_hash` covers the whole block and `clut_hash` the 16 or 256 palette entries (`0000000000000000` for 15-bit).
- Next to each PNG is a `.json` with its size, bit depth, VRAM position, palette position and kind.
- A texel of `0x0000` (transparent on the PS1) gets alpha 0. Everything else is fully opaque.

Dumps come from your own disc. Keep them on your machine and don't share or commit them.

## Lua scripts

Each script runs in its own Lua 5.4.7 sandbox with tables, closures, `string`, `math`, `table`, `utf8`, and a `require()` that can only see your mod's folder. `os`, `io`, `debug`, `coroutine`, `dofile`, `loadfile` and `load` are removed. Every hook gets a budget of 50,000 instructions, so a runaway script can't freeze the game.

The common RPG things don't need memory addresses and work in all four games.

### Hooks

| Hook | When it runs |
| --- | --- |
| `on_boot()` | Once when the game starts, and after `F9` or a hot reload. |
| `on_game_ready()` | Once a save is loaded and the game is actually running. |
| `on_frame()` | Every frame (about 60 a second). |
| `on_area_load(room_id)` | When you enter a new room or area. |
| `on_battle_start()` | When a battle starts. |
| `on_battle_end()` | When a battle ends and you're back on the field or in a menu. |
| `on_turn_begin(char_slot)` | When a party member's battle turn starts (Koudelka: `0` Koudelka, `1` Edward, `2` James). |
| `on_level_up(char_slot)` | When a character reaches the level-up screen. |
| `on_battle_win(total_wins)` | Right when the party wins. |
| `on_ring_result(outcome, streak)` | After any Judgment Ring: `"perfect"`, `"hit"` or `"miss"`, with the current (or just broken) streak. |
| `on_ring_perfect(streak)` | After a Perfect, with the number of Perfects in a row. |
| `on_ring_hit(streak)` | After a hit that wasn't Perfect, with the number of hits in a row. |
| `on_ring_miss(prev_streak)` | After a miss, with the streak that just ended. |
| `on_hotkey(key)` | When `1` to `9`, `0` or `*` is pressed. The function keys belong to the engine, and `Ctrl`/`Shift` + numpad to save states. |
| `on_setting_changed(key, val)` | When the player changes one of your settings in game. Your globals are kept. |

### Built-in functions

| Area | Functions |
| --- | --- |
| Game and money | `is_in_game()`, `game_slug()`, `frame()`, `seconds()`, `get_cash()`, `add_cash(delta)` |
| Battles and ring | `get_battles_won()`, `get_ring_attempts()`, `get_ring_successes()`, `get_ring_perfects()`, `get_max_level()` |
| Party | `heal_party(pct)`, `restore_party_mp(pct)`, `add_party_exp(amount)`, `sync_bench_exp()`, `unlock_all_party()` |
| One character (slot starts at 0) | `get_hero_count()`, `get_hero_joined(slot)`, `get_hero_name(slot)`, `get_hero_level(slot)`, `get_hero_hp(slot)`, `get_hero_max_hp(slot)`, `set_hero_hp(slot, val)`, `get_hero_mp(slot)`, `get_hero_max_mp(slot)`, `set_hero_mp(slot, val)`, `get_hero_exp(slot)`, `set_hero_exp(slot, val)`, `get_hero_weapon_durability(slot)`, `get_hero_weapon_max_durability(slot)` |
| Koudelka menus and visuals | `get_selected_weapon_durability()`, `get_selected_weapon_max_durability()`, `get_selected_weapon_name()`, `set_item_glow(enabled, radius, intensity, hex_color)` |
| Saved data | `save_get(key, default)`, `save_set(key, val)`, `save_delete(key)` |
| Settings | `get_setting(key, default)`, `get_setting_str(key, default)` |
| Input | `is_key_down(name)`, `is_key_pressed(name)`, `is_pad_down(btn)`, `is_pad_pressed(btn)`, `pad_press(btn)`, `pad_block(btn)` |
| Drawing (960x720 virtual screen) | `draw_rect(x, y, w, h, hex, alpha)`, `draw_bar(x, y, w, h, ratio, fg_hex, bg_hex, label, alpha)`, `draw_text(x, y, text, size, hex, alpha)`, `draw_clear()` |
| Sound | `play_sfx(rel_wav_path)`, playing a `.wav` from your mod's `audio/` folder |
| HUD and logging | `toast(msg)` / `notify(msg)`, `hud_set(id, label, value, color_hex)`, `hud_clear(id)`, `hud_clear_all()`, `log(msg)` / `print(...)` |
| Raw memory | `read_u8/u16/u32/s32/f32(addr)`, `write_u8/u16/u32/f32(addr, val)`, `read_str(addr, max)`, `write_str(addr, str)`, `scan_bytes("4B 6F ?? 64", start, end)`, `bit_and/or/xor/shl/shr`, `min`, `max`, `clamp`, `floor`, `ceil`, `abs`, `rand()`, `randint(lo, hi)`, `tostring`, `tonumber` |

`frame()` counts game frames, so it runs faster under Fast Forward. `seconds()` is real time in seconds (a decimal, counted from the first call); use it for anything the player has to read in time, like a gauge that fades out. Engines before December 2026 don't have it, so check first: `local now = seconds and seconds() or frame() / 60`.

### Example: a heal key with a counter on the HUD

```lua
function on_game_ready()
    local uses = save_get("heal_uses", 0)
    hud_set("sanctuary", "SANCTUARY HEALS", tostring(uses), "#7CD992")
    toast("Press 5 to heal the party")
end

function on_hotkey(key)
    if key == "5" and is_in_game() then
        local pct = get_setting("heal_pct", 50)
        heal_party(pct)
        local uses = save_get("heal_uses", 0) + 1
        save_set("heal_uses", uses)
        hud_set("sanctuary", "SANCTUARY HEALS", tostring(uses), "#7CD992")
        log("Heal #" .. uses .. " (+" .. pct .. "% HP)")
        toast("Healed +" .. pct .. "% HP")
    end
end
```

## `.pnach` patches

Put `.pnach` files in `patches/`, or edit them in Mod Studio's **Memory Patches (.pnach)** tab.

```text
// patch=<0 = once at boot, 1 = every frame>,EE,<hex address>,<byte|short|word|extended>,<hex value>
patch=0,EE,00102D30,word,00002710  // SH2: set wallet 0 to 10,000 at boot
```

## Native C++ plugins

For speed or bigger systems, include [`sdk/nocturne_mod_api.h`](../sdk/nocturne_mod_api.h) and export `NocturneModInitV1`:

```cpp
#include "nocturne_mod_api.h"

static void on_frame(const NocturneModApiV1 *api, uint64_t frame_index) {
    (void)frame_index;
    // read and write game memory with api->read_u32 / api->write_u32
}

extern "C" NOCTURNE_MOD_EXPORT bool NocturneModInitV1(
    const NocturneModApiV1 *api, NocturneModCallbacksV1 *out_cbs) {
    if (!api || !out_cbs || api->api_version != NOCTURNE_MOD_API_VERSION) return false;
    out_cbs->on_frame = on_frame;
    return true;
}
```

Build it with the portable compiler, or let Mod Studio's **RAM Map & C++ SDK** tab generate a project (**Generate Layer 4 C++ Plugin Project**):

```powershell
tools\portable\llvm-mingw\bin\clang++.exe -shared -O2 -std=c++20 -I sdk my_plugin.cpp -o my_plugin.dll
```

Put `my_plugin.dll` in `games/<slug>/mods/<YourMod>/plugins/` and set `allow_native_plugins = 1` in `games/<slug>/keys.ini`.

### API v2: the controller and pictures

Export `NocturneModInitV2` instead to get `NocturneModApiV2`. It has everything in v1 (in `api->v1`), plus:

- `set_pad_override(api->host, &pad, frames)` holds controller port 1 for 1 to 600 game frames, starting with the current one. Call it again to change or extend it. When it runs out the player has the controller back, so a plugin that stops can't leave a button held. `clear_pad_override` lets go early.
- `get_player_pad` gives what the player is really pressing, never your override.
- `request_frame` and `take_frame` give you a small RGBA copy of the game picture, without menus or overlays, fitted to a 4:3 box. The engine makes at most two a second. Koudelka only for now: on the PS2 games `request_frame` returns false.
- `on_shutdown` runs right before the plugin is unloaded (mod turned off, mods reloaded, game closing). Stop your threads there.

The engine looks for `NocturneModInitV2` first and falls back to `NocturneModInitV1`, so v1 plugins keep working. Call the v2 functions only from inside a callback. In online co-op the override and the pictures are off. Like any plugin, a v2 plugin pauses achievements.

## Memory addresses

These have been checked against the games.

| Game | Money | Battles won | Ring stats | Party |
| --- | --- | --- | --- | --- |
| SH1 | `0x00100008` (`u32`) | `0x001014A4` (`u32`) | `0x001014AC/B0/B4` | `0x00100280 + i*0x50` (6 slots) |
| SH2: Covenant | `0x00102D30 + (u8[0x00100132]&3)*4` | `0x001016E4` (`u32`) | `0x001017C8/CC/D0` | `0x00100250 + i*0x90` (8 slots) |
| SH3: From the New World | `0x00100D54` (`u32`) | `0x00102734` (`u32`) | `0x00102778 + i*0x90 + {0x0C,0x18,0x1C}` | `0x00100D70 + i*0x84` (7 slots) |
| Koudelka | n/a | n/a | n/a | `GameManager 0x000AF470 -> +0xB0 -> party table [+4/+8/+C]` (fallbacks: root `0x000B59A0` minus `0x44/48/4C`, and `0x000B4100`) |

## Sharing your mod

Click **Export .nocturne-mod** in Mod Studio. You get one file with your `mod.json`, `scripts/`, `patches/`, `files/`, `textures/`, `video/`, `models/` and `audio/`. Players install it with **Import .zip / .nocturne-mod** in the launcher's **Mods & Packs**.

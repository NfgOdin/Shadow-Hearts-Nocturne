# Written by NFG.
"""Koudelka (NTSC-U) game state from RAM, read through the bridge.

The addresses and checks match host/psx_game_state.hpp, which the engine uses for card drops and the item glow.
Scene ids are the first word of the loaded overlay plus GameManager +0x378, measured 2026-12-11 (rooms 4/1, going into
a battle 4/2, battles 5, scripted scenes 7, movies 6). Anything else is "unknown": the pause menu is not mapped yet.
"""
from __future__ import annotations

import struct
from dataclasses import dataclass, field

from ..bridge import Bridge

NAMES = ("Koudelka", "Edward", "James")
_PTR_OFFSETS = (0x54, 0x50, 0x4C)
_GAME_MANAGER = 0x800AF470
_OVERLAY_WORD = 0x800B6DF0
_PARTY_ROOT = 0x800B4100
_ROOM = 0x800B6B08
_ROOM_FALLBACK = 0x800B41D0
_PLAYTIME = 0x800B42E8

# Scenes where a picture is fine to take. Movies never: see tools/ai_player/README.md.
PICTURE_SAFE = {"field", "entering_battle", "battle", "level_up", "script"}


def _in_ram(va: int, n: int = 1) -> bool:
    return 0x80000000 <= va and va - 0x80000000 + n <= 0x200000


@dataclass
class Member:
    name: str
    joined: bool
    level: int
    hp: tuple[int, int]
    mp: tuple[int, int]


@dataclass
class State:
    game_found: bool = False
    scene: str = "unknown"
    room: int = 0
    playtime_frames: int = 0
    party: list[Member] = field(default_factory=list)

    def line(self) -> str:
        if not self.game_found:
            return "Koudelka not loaded yet (title screen, boot or another game)"
        party = "  ".join(f"{m.name} Lv{m.level} HP {m.hp[0]}/{m.hp[1]} MP {m.mp[0]}/{m.mp[1]}" for m in self.party if m.joined)
        return f"{self.scene:<15} room {self.room:<4} {party}"


def read_state(b: Bridge) -> State:
    sig1, sig2, gm_b, ov_b, root_b, room_b, room2_b, play_b = b.read(
        (0x8001231C, 15), (0x8001705C, 9), (_GAME_MANAGER, 4), (_OVERLAY_WORD, 4), (_PARTY_ROOT, 4),
        (_ROOM, 4), (_ROOM_FALLBACK, 4), (_PLAYTIME, 4))
    st = State()
    if sig1 != b"KoudelkaDiscNo\0" or sig2 != b"Koudelka\0":
        return st
    st.game_found = True
    gm, overlay, root = (struct.unpack("<I", x)[0] for x in (gm_b, ov_b, root_b))

    mode = level_up = 0
    if _in_ram(gm, 0x37C):
        mode_b, lvl_b = b.read((gm + 0x378, 4), (gm + 0x358, 4))
        mode, level_up = struct.unpack("<I", mode_b)[0], struct.unpack("<I", lvl_b)[0]
    if level_up:
        st.scene = "level_up"
    elif overlay == 4:
        st.scene = {1: "field", 2: "entering_battle"}.get(mode, "unknown")
    else:
        st.scene = {5: "battle", 6: "movie", 7: "script"}.get(overlay, "unknown")

    room = struct.unpack("<I", room_b)[0]
    if room == 0 or room >= 0x400:
        room = struct.unpack("<I", room2_b)[0]
    st.room = room
    st.playtime_frames = struct.unpack("<I", play_b)[0]

    # The GameManager's party table first: on a disc 4 save (2026-12-14) the old root at 0x800B4100 held junk while
    # this table had all three. The old root stays as a fallback.
    actors: list[int] = []
    if _in_ram(gm, 0xB4):
        table = struct.unpack("<I", b.read((gm + 0xB0, 4))[0])[0]
        if _in_ram(table, 0x10):
            actors = [struct.unpack("<I", p)[0] for p in b.read((table + 4, 4), (table + 8, 4), (table + 12, 4))]
    if not any(_in_ram(a, 0x500) for a in actors) and 0x80010100 <= root < 0x801FF000:
        actors = [struct.unpack("<I", p)[0] for p in b.read(*((root - off, 4) for off in _PTR_OFFSETS))]
    if actors:
        valid = [(i, a) for i, a in enumerate(actors) if _in_ram(a, 0x500)]
        blocks = b.read(*((a, 0x500) for _, a in valid)) if valid else []
        for (i, _), blk in zip(valid, blocks):
            if blk[0x146:0x146 + len(NAMES[i]) + 1] != NAMES[i].encode() + b"\0" or blk[0x4BC] != i:
                continue
            # u8 at +0x477 matched the menu (41/39/39) on all ten of the player's disc 4 saves; +0x2D8 read 1 there.
            level = blk[0x477]
            hp_c, hp_m = struct.unpack_from("<HH", blk, 0x410)
            mp_c, mp_m = struct.unpack_from("<HH", blk, 0x420)
            if not 10 <= hp_m <= 9999:
                continue
            st.party.append(Member(NAMES[i], blk[0x4BA] != 0, level, (hp_c, hp_m), (mp_c, mp_m)))
    return st


# The in-game Config is a remap by physical button (host/kdl_save_hint.hpp config_button): entry i is the physical
# Triangle, Circle, Cross, Square and holds the default-layout button a press of it stands for, in the game's bits.
# Battles follow it too (measured 2026-12-17, default layout): Look/Open confirms, Run/Close cancels, Menu opens the
# Escape box from the command menu.
_CONFIG = (0x801D94B8, 0x801FF9A0)
_PHYSICAL = ("triangle", "circle", "cross", "square")
_GAME_BITS = (0x4000, 0x1000, 0x2000, 0x8000)  # default layout: Run/Close, Menu, Look/Open, unassigned


def config_buttons(table: bytes, copy: bytes) -> dict[str, str]:
    """Which physical button confirms, cancels and opens the menu. The default layout when the table is unreadable."""
    default = {"cancel": "triangle", "menu": "circle", "confirm": "cross"}
    if len(table) < 8 or table[:8] != copy[:8]:
        return default
    vals = struct.unpack_from("<4H", table)
    if sorted(vals) != sorted(_GAME_BITS):
        return default
    return {action: _PHYSICAL[vals.index(_GAME_BITS[i])] for i, action in ((0, "cancel"), (1, "menu"), (2, "confirm"))}


def read_buttons(b: Bridge) -> dict[str, str]:
    table, copy = b.read((_CONFIG[0], 8), (_CONFIG[1], 8))
    return config_buttons(table, copy)


# Battle command menu: Action, Move, Wait, Status. A heap object, a new one each time the menu opens, so it is found by
# its shape. Measured 2026-12-17 on the player's slot 8 battle (Koudelka, Edward, James, about 20 turns, the same
# fields on every opening): +0x6C screen position 77,60; +0x88 handler 0x80014450; +0xB8 5; +0xC4 item count 4;
# +0xC8 and +0xCC the cursor; +0xD0 low byte 0x80 while it has focus, 0x40 while the Action list is open over it.
# It is freed during target select, attacks and enemy turns. A fresh menu opens on Action, or on Move once that
# character has acted.
ACTION, MOVE, WAIT, STATUS = range(4)
_MENU_AREA = (0x80100000, 0x100000)
_MENU_POS = b"\x4d\x00\x3c\x00"
_MENU_SIZE = 0xD4


@dataclass(frozen=True)
class BattleMenu:
    addr: int
    cursor: int
    focused: bool


def parse_menu(blob: bytes, at: int, addr: int) -> BattleMenu | None:
    """The command menu if `blob[at:]` (game address `addr`) holds one."""
    if at < 0 or at + _MENU_SIZE > len(blob):
        return None
    if (blob[at + 0x6C:at + 0x70] != _MENU_POS or blob[at + 0x88:at + 0x8C] != b"\x50\x44\x01\x80"
            or blob[at + 0xB8] != 5 or blob[at + 0xC4] != 4):
        return None
    cursor = blob[at + 0xC8]
    if cursor > STATUS or blob[at + 0xCC] != cursor or blob[at + 0xD0] not in (0x40, 0x80):
        return None
    return BattleMenu(addr, cursor, blob[at + 0xD0] == 0x80)


def find_battle_menu(b: Bridge, hint: int | None = None) -> BattleMenu | None:
    """The open command menu, or None. `hint` is where it was last time: checked first, so most calls read 212 bytes."""
    if hint is not None:
        menu = parse_menu(b.read((hint, _MENU_SIZE))[0], 0, hint)
        if menu is not None:
            return menu
    start, size = _MENU_AREA
    area = b.read((start, size))[0]
    found = []
    i = area.find(_MENU_POS)
    while i >= 0:
        menu = parse_menu(area, i - 0x6C, start + i - 0x6C)
        if menu is not None:
            found.append(menu)
        i = area.find(_MENU_POS, i + 1)
    # Only ever one met; if two show up, the one with focus is the live one.
    found.sort(key=lambda m: not m.focused)
    return found[0] if found else None


# Every list in battle (the command menu above, the Action list, the Magic list) is the same widget, measured
# 2026-12-17: handler 0x80014450 at +0x88, item count at +0xC4, the cursor at +0xC8 and again at +0xCC, and +0xD0 low
# byte 0x80 while it has focus. The Action list holds Attack, Magic, Items, Weapon and opens on Attack. The Magic list
# holds all 15 spells, greys the ones that can't be cast now, and opens on the last spell used.
_HANDLER = b"\x50\x44\x01\x80"
ATTACK, MAGIC, ITEMS, WEAPON = range(4)
# Magic list order on screen (first eight seen; the Fortify spells after STR are in the experience order, inferred).
SPELLS = ("Heal", "Flare", "Geyser", "Tornado", "Megalith", "Revive", "Reflect", "FortifySTR", "FortifyVIT",
          "FortifyDEX", "FortifyAGL", "FortifyINT", "FortifyPIE", "FortifyMND", "FortifyLUC")
# Spell experience at actor +0x578, u16 each, in this order; level = exp // 1024 + 1.
_SPELL_EXP = ("Heal", "FortifySTR", "FortifyVIT", "FortifyDEX", "FortifyAGL", "FortifyINT", "FortifyPIE", "FortifyMND",
              "FortifyLUC", "Revive", "Flare", "Geyser", "Tornado", "Megalith", "Reflect")
DAMAGE_SPELLS = ("Flare", "Geyser", "Tornado", "Megalith")
# Target select: the square under the target cursor, s32 world x at 0x801FEC64 and depth at 0x801FEC6C (2400 a
# square, like the board). The cursor starts on the caster and each d-pad press jumps to the next unit that way
# within the spell's range; a press with nothing that way leaves it. Same address in the slot 8 and slot 5 battles.
_TARGET = 0x801FEC64


@dataclass(frozen=True)
class ListMenu:
    addr: int
    count: int
    cursor: int
    focused: bool


def find_list(b: Bridge, count: int, hint: int | None = None) -> ListMenu | None:
    """The open list with `count` items (4 the Action list, 15 the Magic list, 2 "You got items!"), the focused one first. The
    command menu is never returned: it also has 4 items, and it is still focused for a moment after Action is
    confirmed."""
    def parse(blob: bytes, at: int, addr: int) -> ListMenu | None:
        if (at < 0 or at + _MENU_SIZE > len(blob) or blob[at + 0x88:at + 0x8C] != _HANDLER
                or blob[at + 0x6C:at + 0x70] == _MENU_POS):  # the command menu has 4 items too
            return None
        # +0xCC is the selected row; +0xC8 where the cursor sits on screen, which stops at the last visible row
        # (8) while the list scrolls. Measured on the 20 row Items list.
        n, cur = blob[at + 0xC4], blob[at + 0xCC]
        if n != count or cur >= n or blob[at + 0xC8] > cur or blob[at + 0xD0] & 0x3F:
            return None
        return ListMenu(addr, n, cur, blob[at + 0xD0] == 0x80)
    if hint is not None:
        got = parse(b.read((hint, _MENU_SIZE))[0], 0, hint)
        if got is not None:
            return got
    start, size = _MENU_AREA
    area = b.read((start, size))[0]
    found = []
    i = area.find(_HANDLER)
    while i >= 0:
        got = parse(area, i - 0x88, start + i - 0x88)
        if got is not None:
            found.append(got)
        i = area.find(_HANDLER, i + 1)
    found.sort(key=lambda m: not m.focused)
    return found[0] if found else None


# The Items list (Action > Items), measured on slot 8: the same list widget at screen position e0008a00, one row per
# item in the bag. Its +0x28 points to an object holding the row count at +0x48 and one item id per row from +0x4C.
_ITEMS_POS = b"\xe0\x00\x8a\x00"
ITEM_IDS = {"High Listel": 0x00, "Potion": 0x01, "Antidote": 0x06, "Listel": 0x07, "Panacea": 0x08, "High Potion": 0x0C}


def find_items(b: Bridge) -> tuple[ListMenu, list[int]] | None:
    """The open, focused Items list and the item id on each row."""
    start, size = _MENU_AREA
    area = b.read((start, size))[0]
    i = area.find(_HANDLER)
    while i >= 0:
        at = i - 0x88
        if at >= 0 and area[at + 0x6C:at + 0x70] == _ITEMS_POS and area[at + 0xD0] == 0x80:
            n, cur = area[at + 0xC4], area[at + 0xCC]
            rows = struct.unpack_from("<I", area, at + 0x28)[0]
            if 0 < n and cur < n and _in_ram(rows, 0x4C + n):
                count, = struct.unpack("<I", b.read((rows + 0x48, 4))[0])
                if count == n:
                    ids = list(b.read((rows + 0x4C, n))[0])
                    return ListMenu(start + at, n, cur, True), ids
        i = area.find(_HANDLER, i + 1)
    return None


def spell_levels(b: Bridge, party_index: int) -> dict[str, int]:
    """Each spell's level for a party member, from its experience."""
    ptr = struct.unpack("<I", b.read((_UNITS + 4 * (3 + party_index), 4))[0])[0]
    if not _in_ram(ptr, 0x598):
        return {}
    raw = b.read((ptr + 0x578, 30))[0]
    return {name: struct.unpack_from("<H", raw, 2 * i)[0] // 1024 + 1 for i, name in enumerate(_SPELL_EXP)}


def read_target(b: Bridge) -> tuple[int, int]:
    """The board square under the target cursor (col, row). Only meaningful in target select."""
    x, _y, z = struct.unpack("<iii", b.read((_TARGET, 12))[0])
    return round(x / SQUARE), round(z / SQUARE)


# Battle board. Measured 2026-12-17 on the player's slot 8 battle and a random battle from slot 5:
# - 0x800AFA58: six pointers, three enemy slots (0 when empty), then Koudelka, Edward, James. Every unit uses the
#   party's actor layout: HP at +0x410, index at +0x4BC (party 0 to 2, enemies from 3).
# - Unit +0x1B4 points at its model; the model's world position is three s32 at +0x18 (x), +0x1C (height), +0x20
#   (depth). One square is 2400 units. Rows run -3 (the party's home row) to 3 (the enemies'), seven in all: in the
#   slot 5 battle the party stood on -3 and the enemy on 3, exact squares. Edward stepping left went -1 to -2 and
#   James stepping forward -3 to -2, exactly. Columns seen: -2 to 1.
# Rules from the game's printed strategy guide (the player's copy, read 2026-12-17), not measured yet:
# - Five squares wide (columns -2 to 2). It says six deep, which the seven rows above contradict.
# - A move covers up to three squares and can't pass through an occupied square.
# - No unit steps into a row that a conscious unit of the other side stands in, so it can't walk past it either.
#   A knocked out character no longer holds the row. Paralyzed ones still do.
# - Melee reaches the eight squares around (diagonals count), except spears. Firearms reach almost anywhere but need
#   loaded ammunition and a clear line of fire.
# The player's own rule of thumb (each side's home row only ever holds that side) follows from the row rule.
_UNITS = 0x800AFA58
# Whose turn: party index (0 Koudelka, 1 Edward, 2 James) of the acting character, right once the command menu has
# focus (nine turns on slot 8 against the shifted name in the HP panel). Earlier or later in a turn it can lag.
_ACTOR = 0x800B4D5C
SQUARE = 2400
ROWS = (-3, 3)
COLS = (-2, 2)
MOVE_SQUARES = 3


@dataclass(frozen=True)
class Unit:
    index: int
    name: str
    enemy: bool
    hp: tuple[int, int]
    col: int
    row: int
    mp: tuple[int, int] = (0, 0)
    poisoned: bool = False

    @property
    def up(self) -> bool:
        return self.hp[0] > 0


# Status, measured on slot 8: bit 0x20 of unit +0x46D is poison (an Antidote clears it, and Edward's set when an
# enemy poisoned him), with a countdown at +0x47A. The other bits aren't mapped yet.
_STATUS, _POISON = 0x46D, 0x20


def read_board(b: Bridge) -> list[Unit]:
    """Every unit on the battle board, party first. Empty outside battles."""
    ptrs = struct.unpack("<6I", b.read((_UNITS, 24))[0])
    live = [(slot, p) for slot, p in enumerate(ptrs) if _in_ram(p, 0x500)]
    if not live:
        return []
    blocks = b.read(*((p, 0x500) for _, p in live))
    models = [struct.unpack_from("<I", blk, 0x1B4)[0] for blk in blocks]
    good = [(s, blk, m) for (s, _), blk, m in zip(live, blocks, models) if _in_ram(m, 0x24)]
    poses = b.read(*((m + 0x18, 12) for _, _, m in good)) if good else []
    out = []
    for (slot, blk, _), pos in zip(good, poses):
        x, _y, z = struct.unpack("<iii", pos)
        enemy = slot < 3
        idx = blk[0x4BC]
        name = f"Enemy {slot + 1}" if enemy else (NAMES[idx] if idx < 3 else f"Ally {idx}")
        hp = struct.unpack_from("<HH", blk, 0x410)
        mp = struct.unpack_from("<HH", blk, 0x420)
        out.append(Unit(idx, name, enemy, hp, round(x / SQUARE), round(z / SQUARE), mp,
                        bool(blk[_STATUS] & _POISON)))
    out.sort(key=lambda u: (u.enemy, u.index))
    return out


def read_actor(b: Bridge) -> int:
    """The acting party member's index. Only meaningful while the command menu has focus."""
    return b.read((_ACTOR, 1))[0][0]


def move_limits(units: list[Unit]) -> tuple[int, int]:
    """The farthest row the party may step into, and the nearest row enemies may: one short of the other side's
    closest conscious unit, and never the other side's home row."""
    enemies = [u.row for u in units if u.enemy and u.up]
    party = [u.row for u in units if not u.enemy and u.up]
    party_max = min([ROWS[1] - 1] + [r - 1 for r in enemies])
    enemy_min = max([ROWS[0] + 1] + [r + 1 for r in party])
    return party_max, enemy_min


# Move mode, measured 2026-12-17 on slots 8 and 5: each d-pad press extends the path one square and confirm walks it.
# With the camera behind a party member, up is toward the enemies (+row), down back, left and right along the row,
# and that holds for every press of a path. A path ending in a row the rule forbids is refused: confirm does nothing
# and Move mode stays open until cancelled.
_STEPS = {(1, 0): "right", (-1, 0): "left", (0, 1): "up", (0, -1): "down"}


def paths(unit: Unit, units: list[Unit]) -> dict[tuple[int, int], list[str]]:
    """Every square `unit` can move to this turn, with the presses that walk there: up to three steps of one square
    (no diagonals), through and onto empty squares only, inside its side's row limit."""
    party_max, enemy_min = move_limits(units)
    taken = {(u.col, u.row) for u in units if u is not unit}
    ok_row = (lambda r: r >= enemy_min) if unit.enemy else (lambda r: r <= party_max)
    start = (unit.col, unit.row)
    found: dict[tuple[int, int], list[str]] = {start: []}
    edge = [start]
    for _ in range(MOVE_SQUARES):
        nxt = []
        for c, r in edge:
            for (dc, dr), key in _STEPS.items():
                sq = (c + dc, r + dr)
                if (sq in found or sq in taken or not COLS[0] <= sq[0] <= COLS[1] or not ROWS[0] <= sq[1] <= ROWS[1]
                        or not ok_row(sq[1])):
                    continue
                found[sq] = found[(c, r)] + [key]
                nxt.append(sq)
        edge = nxt
    del found[start]
    return found


def reachable(unit: Unit, units: list[Unit]) -> set[tuple[int, int]]:
    return set(paths(unit, units))


def approach(unit: Unit, units: list[Unit], goal: tuple[int, int],
             keep_away: bool = False) -> tuple[tuple[int, int], list[str]] | None:
    """The move that ends closest to `goal`, for a healer walking into range of an ally or a mage into range of a
    foe. With keep_away, squares in melee reach of a conscious foe are left out."""
    foes = [f for f in units if f.enemy != unit.enemy and f.up]

    def gap(sq: tuple[int, int]) -> int:
        return max(abs(sq[0] - goal[0]), abs(sq[1] - goal[1]))

    def exposed(sq: tuple[int, int]) -> bool:
        return any(max(abs(sq[0] - f.col), abs(sq[1] - f.row)) <= 1 for f in foes)

    options = {sq: keys for sq, keys in paths(unit, units).items() if not (keep_away and exposed(sq))}
    if not options:
        return None
    best = min(options, key=lambda sq: (gap(sq), len(options[sq])))
    if gap(best) >= gap((unit.col, unit.row)):
        return None
    return best, options[best]


def plan_move(unit: Unit, units: list[Unit], guard: list[Unit] | None = None) -> tuple[tuple[int, int], list[str]] | None:
    """Where `unit` should walk to get a conscious foe in melee reach, and the presses for it. If no square this turn
    reaches one, the square that ends closest to a foe, when that is closer than where it stands. None to stay."""
    foes = [f for f in units if f.enemy != unit.enemy and f.up]
    if not foes:
        return None

    def gap(sq: tuple[int, int]) -> int:
        return min(max(abs(sq[0] - f.col), abs(sq[1] - f.row)) for f in foes)

    here = gap((unit.col, unit.row))
    if here <= 1:
        return None
    options = paths(unit, units)
    if not options:
        return None
    def cover(sq: tuple[int, int]) -> int:
        """For a tank: how far the square is from standing in front of the allies it guards (0 right in front)."""
        if not guard:
            return 0
        return min((abs(sq[0] - g.col) if sq[1] > g.row else 9) for g in guard)

    # Closest to a foe first, then (for a tank) in front of the back line, then the shortest walk (a long walk makes
    # the next turn come later), then stay central.
    best = min(options, key=lambda sq: (gap(sq), cover(sq), len(options[sq]), abs(sq[0])))
    if gap(best) >= here:
        return None
    return best, options[best]


def in_melee(a: Unit, b: Unit) -> bool:
    """Adjacent, diagonals included: in reach of a melee weapon other than a spear."""
    return (a.col, a.row) != (b.col, b.row) and abs(a.col - b.col) <= 1 and abs(a.row - b.row) <= 1


def square_name(col: int, row: int) -> str:
    """Chess style: files a to e left to right, ranks 1 (party home row) to 7 (enemy home row)."""
    return f"{chr(ord('a') + col - COLS[0])}{row - ROWS[0] + 1}"


def draw_board(units: list[Unit]) -> str:
    at = {(u.col, u.row): u for u in units}
    files = "".join(f" {chr(ord('a') + c - COLS[0])}" for c in range(COLS[0], COLS[1] + 1))
    lines = ["  " + files]
    for row in range(ROWS[1], ROWS[0] - 1, -1):
        cells = []
        for col in range(COLS[0], COLS[1] + 1):
            u = at.get((col, row))
            mark = "." if u is None else (str(u.index - 2) if u.enemy else u.name[0])
            cells.append(" " + (mark.lower() if u is not None and not u.up else mark))
        lines.append(f"{row - ROWS[0] + 1} " + "".join(cells))
    for u in units:
        foes = [f.name for f in units if f.enemy != u.enemy and f.up and in_melee(u, f)]
        reach = f"  in melee reach of {', '.join(foes)}" if foes and u.up else ""
        lines.append(f"  {u.name:<9} {square_name(u.col, u.row)}  HP {u.hp[0]}/{u.hp[1]}{reach}")
    return "\n".join(lines)

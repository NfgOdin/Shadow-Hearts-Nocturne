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

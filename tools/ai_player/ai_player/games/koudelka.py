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

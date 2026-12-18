#!/usr/bin/env python3
"""Disc-free tests for the AI Player's Koudelka battle reader and auto-battle turn choices (tools/ai_player)."""

import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools" / "ai_player"))
from ai_player import battle as ab  # noqa: E402
from ai_player.games import koudelka as kd  # noqa: E402


def menu_blob(cursor: int, focus: int = 0x80, flags: int = 0) -> bytearray:
    """A command menu object as measured on the player's slot 8 battle."""
    obj = bytearray(0xD8)
    obj[0x6C:0x70] = b"\x4d\x00\x3c\x00"
    struct.pack_into("<I", obj, 0x88, 0x80014450)
    struct.pack_into("<I", obj, 0xB8, 5)
    struct.pack_into("<III", obj, 0xC4, 4, cursor, cursor)
    struct.pack_into("<I", obj, 0xD0, (flags << 16) | focus)
    return obj


def test_parse_menu() -> None:
    for cur in range(4):
        m = kd.parse_menu(bytes(menu_blob(cur)), 0, 0x801B1768)
        assert m == kd.BattleMenu(0x801B1768, cur, True), m
    # Koudelka's menu after she acted carried 0x9241 in the high half: still a focused menu.
    assert kd.parse_menu(bytes(menu_blob(1, flags=0x9241)), 0, 0).focused
    assert not kd.parse_menu(bytes(menu_blob(0, focus=0x40)), 0, 0).focused
    bad = menu_blob(1)
    bad[0xCC] = 2  # the two cursor copies disagree
    assert kd.parse_menu(bytes(bad), 0, 0) is None
    bad = menu_blob(1)
    bad[0x88] = 0  # another object at the same screen position
    assert kd.parse_menu(bytes(bad), 0, 0) is None
    assert kd.parse_menu(bytes(menu_blob(4)), 0, 0) is None
    assert kd.parse_menu(bytes(menu_blob(1))[:0x40], 0, 0) is None


def test_config_buttons() -> None:
    default = struct.pack("<4H", 0x4000, 0x1000, 0x2000, 0x8000)
    assert kd.config_buttons(default, default) == {"cancel": "triangle", "menu": "circle", "confirm": "cross"}
    # Issue #20's layout: Menu on Triangle, Look/Open on Circle, Run/Close on Cross.
    moved = struct.pack("<4H", 0x1000, 0x2000, 0x4000, 0x8000)
    assert kd.config_buttons(moved, moved) == {"cancel": "cross", "menu": "triangle", "confirm": "circle"}
    # Copies that disagree, or a table that isn't the four buttons once each, fall back to the default.
    assert kd.config_buttons(moved, default)["confirm"] == "cross"
    junk = struct.pack("<4H", 0x4000, 0x4000, 0x2000, 0x8000)
    assert kd.config_buttons(junk, junk)["confirm"] == "cross"


class FakeBridge:
    lockstep = True

    def __init__(self) -> None:
        self.pressed: list[tuple[str, ...]] = []

    def press(self, steps, wait=True) -> None:
        self.pressed += [s.buttons for s in steps if s.buttons]

    def read(self, *areas):
        table = struct.pack("<4H", 0x4000, 0x1000, 0x2000, 0x8000)
        return [table for _ in areas]


def make() -> tuple[ab.AutoBattle, FakeBridge]:
    fb = FakeBridge()
    return ab.AutoBattle(fb, say=lambda _t: None), fb


def test_turn_choices() -> None:
    res = ab.Result("")
    # A fresh menu on Action: Action, Attack, target.
    bot, fb = make()
    bot.turn(kd.BattleMenu(1, kd.ACTION, True), res)
    assert fb.pressed == [("cross",)] * 3, fb.pressed
    # The same menu still up on Action after that: the attack didn't go, so go down to Wait, read again, confirm.
    fb.pressed.clear()
    bot.turn(kd.BattleMenu(1, kd.ACTION, True), res)
    assert fb.pressed == [("down",), ("down",)], fb.pressed
    fb.pressed.clear()
    bot.turn(kd.BattleMenu(1, kd.WAIT, True), res)
    assert fb.pressed == [("cross",)] and res.turns == 1 and res.attacks == 1
    # Opened on Move (the character already acted): one step down, then Wait.
    bot, fb = make()
    bot.turn(kd.BattleMenu(2, kd.MOVE, True), res)
    assert fb.pressed == [("down",)], fb.pressed
    # From Status, up to Wait.
    bot, fb = make()
    bot.turn(kd.BattleMenu(2, kd.STATUS, True), res)
    assert fb.pressed == [("up",)], fb.pressed
    # The Action list is open over the menu: back out with Run/Close.
    bot, fb = make()
    bot.turn(kd.BattleMenu(3, kd.ACTION, False), res)
    assert fb.pressed == [("triangle",)], fb.pressed
    # After a dead-end attack was cancelled, the next Action menu waits instead of attacking again.
    bot, fb = make()
    bot.blocked = True
    bot.turn(kd.BattleMenu(4, kd.ACTION, True), res)
    assert fb.pressed == [("down",), ("down",)], fb.pressed


def test_low_member() -> None:
    st = kd.State(game_found=True, scene="battle", party=[
        kd.Member("Koudelka", True, 42, (300, 900), (1, 1)),
        kd.Member("Edward", True, 40, (100, 4356), (1, 1)),
        kd.Member("James", False, 40, (0, 1936), (1, 1)),
    ])
    assert ab.low_member(st, 0.25).name == "Edward"
    assert ab.low_member(st, 0.01) is None  # James is not in the party, so his 0 HP doesn't count


def main() -> int:
    tests = [test_parse_menu, test_config_buttons, test_turn_choices, test_low_member]
    for t in tests:
        t()
    print(f"ai_player_test: {len(tests)} tests passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())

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
    bot.blocked, bot.actor = True, 0  # the same character as before the cancel
    bot.turn(kd.BattleMenu(4, kd.ACTION, True), res)
    assert fb.pressed == [("down",), ("down",)], fb.pressed


def test_moves() -> None:
    U = kd.Unit
    # The slot 5 random battle as it starts: party on rank 1, the enemy on d7.
    start = [U(0, "Koudelka", False, (900, 900), 0, -3), U(1, "Edward", False, (900, 900), -1, -3),
             U(2, "James", False, (1600, 1600), 1, -3), U(3, "Enemy 1", True, (2704, 2704), 0, 3)]
    p = kd.paths(start[2], start)
    assert p[(1, 0)] == ["up", "up", "up"] and (1, 1) not in p  # three squares at most
    assert (0, -3) not in p and (2, -3) in p                     # never onto Koudelka
    # Measured: James walked d1 to d4 with up, up, up; the planner picks that walk.
    assert kd.plan_move(start[2], start) == ((1, 0), ["up", "up", "up"])
    # A foe already in reach: stay. Edward at b2 next to the enemy on c3 (the slot 8 battle).
    s8 = [U(0, "Koudelka", False, (508, 900), 0, -3), U(1, "Edward", False, (4356, 4356), -1, -2),
          U(2, "James", False, (1936, 1936), 1, -2), U(3, "Enemy 1", True, (8063, 11664), 0, -1)]
    assert kd.plan_move(s8[1], s8) is None
    # Koudelka on c1 could step up to c2 between the two and reach it (auto-battle keeps her back; see ADVANCE).
    assert kd.plan_move(s8[0], s8) == ((0, -2), ["up"])
    # Paths go around units: Edward at b1 boxed by Koudelka at c1 and James at b2 has to go via a1.
    boxed = [U(0, "Koudelka", False, (9, 9), 0, -3), U(1, "Edward", False, (9, 9), -1, -3),
             U(2, "James", False, (9, 9), -1, -2), U(3, "Enemy 1", True, (9, 9), -1, 3)]
    assert kd.paths(boxed[1], boxed)[(-2, -1)] == ["left", "up", "up"]
    # No conscious foe: nowhere to go.
    assert kd.plan_move(start[1], start[:3] + [U(3, "Enemy 1", True, (0, 9), 0, 3)]) is None


def test_move_turn() -> None:
    res = ab.Result("")
    U = kd.Unit
    units = [U(1, "Edward", False, (900, 900), -1, -3), U(3, "Enemy 1", True, (9, 9), -1, 1)]
    orig = kd.read_board, kd.read_actor
    kd.read_board, kd.read_actor = (lambda b: units), (lambda b: 1)
    try:
        bot, fb = make()
        # On Action with the enemy out of reach: one step down to Move, then read again.
        bot.turn(kd.BattleMenu(1, kd.ACTION, True), res)
        assert fb.pressed == [("down",)] and bot.want_move == ["up", "up", "up"], (fb.pressed, bot.want_move)
        fb.pressed.clear()
        # On Move: confirm, walk the path, confirm.
        bot.turn(kd.BattleMenu(1, kd.MOVE, True), res)
        assert fb.pressed == [("cross",), ("up",), ("up",), ("up",), ("cross",)] and res.moves == 1, fb.pressed
        fb.pressed.clear()
        # Back on Action after the walk: attack, not another move.
        bot.turn(kd.BattleMenu(2, kd.ACTION, True), res)
        assert fb.pressed == [("cross",)] * 3, fb.pressed
        # The cursor wasn't on Move when the move was due: drop it and decide again, never confirm the wrong entry.
        bot, fb = make()
        bot.turn(kd.BattleMenu(1, kd.ACTION, True), res)
        fb.pressed.clear()
        bot.turn(kd.BattleMenu(1, kd.ACTION, True), res)
        assert fb.pressed == [] and bot.want_move is None
        # Koudelka stays back.
        kd.read_actor = lambda b: 0
        bot, fb = make()
        bot.turn(kd.BattleMenu(1, kd.ACTION, True), res)
        assert fb.pressed == [("cross",)] * 3, fb.pressed
    finally:
        kd.read_board, kd.read_actor = orig


def test_low_member() -> None:
    st = kd.State(game_found=True, scene="battle", party=[
        kd.Member("Koudelka", True, 42, (300, 900), (1, 1)),
        kd.Member("Edward", True, 40, (100, 4356), (1, 1)),
        kd.Member("James", False, 40, (0, 1936), (1, 1)),
    ])
    assert ab.low_member(st, 0.25).name == "Edward"
    assert ab.low_member(st, 0.01) is None  # James is not in the party, so his 0 HP doesn't count


def test_board() -> None:
    U = kd.Unit
    # The player's slot 8 battle as read: the enemy right in front of Koudelka.
    units = [U(0, "Koudelka", False, (508, 900), 0, -3), U(1, "Edward", False, (4356, 4356), -1, -2),
             U(2, "James", False, (1936, 1936), 1, -2), U(3, "Enemy 1", True, (8063, 11664), 0, -1)]
    assert kd.square_name(0, -3) == "c1" and kd.square_name(-2, 3) == "a7" and kd.square_name(2, -3) == "e1"
    # Nobody steps into a row the other side holds: the party stops at row -2, the enemy at -1 (Edward's row is -2).
    assert kd.move_limits(units) == (-2, -1)
    # Both sides on their home rows (the slot 5 random battle): each can come up to one short of the other.
    start = [U(0, "Koudelka", False, (900, 900), 0, -3), U(3, "Enemy 1", True, (2704, 2704), 0, 3)]
    assert kd.move_limits(start) == (2, -2)
    # A knocked out character no longer holds the row.
    assert kd.move_limits([U(0, "Koudelka", False, (0, 900), 0, 1), U(3, "Enemy 1", True, (5, 9), 0, 3)]) == (2, -2)
    # Melee reach includes diagonals.
    assert kd.in_melee(units[0], units[3]) is False  # two rows apart
    assert kd.in_melee(units[1], units[3]) and kd.in_melee(units[2], units[3])
    # Edward at b2 may move along row -2 but not into the enemy's row or through James or Koudelka.
    r = kd.reachable(units[1], units)
    assert all(row <= -2 for _c, row in r), r
    assert (1, -2) not in r and (0, -3) not in r and (0, -2) in r and (-2, -3) in r
    assert (2, -2) not in r  # past James, and four steps away anyway
    art = kd.draw_board(units).splitlines()
    assert art[0].split() == list("abcde")
    assert art[5].split() == ["3", ".", ".", "1", ".", "."], art[5]
    assert art[6].split() == ["2", ".", "E", ".", "J", "."], art[6]
    assert art[7].split() == ["1", ".", ".", "K", ".", "."], art[7]
    assert "  Edward    b2  HP 4356/4356  in melee reach of Enemy 1" in art, art
    assert "Enemy 1   c3  HP 8063/11664  in melee reach of Edward, James" in art[-1]


def main() -> int:
    tests = [test_parse_menu, test_config_buttons, test_turn_choices, test_low_member, test_board, test_moves, test_move_turn]
    for t in tests:
        t()
    print(f"ai_player_test: {len(tests)} tests passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())

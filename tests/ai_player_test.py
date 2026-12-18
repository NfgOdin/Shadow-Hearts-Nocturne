#!/usr/bin/env python3
"""Disc-free tests for the AI Player's Koudelka battle reader and auto-battle turn choices (tools/ai_player)."""

import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools" / "ai_player"))
from ai_player import battle as ab  # noqa: E402
from ai_player import roles  # noqa: E402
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


U = kd.Unit
# Edward next to the enemy, no MP: the plain attack-or-wait case.
NEXT_TO = [U(1, "Edward", False, (900, 900), -1, -2), U(3, "Enemy 1", True, (9, 9), -1, -1)]


class World:
    """Stands in for the game's board, whose turn it is and the spell levels."""

    def __init__(self, units, actor=1, levels=None) -> None:
        self.units, self.actor, self.levels = units, actor, levels or {}

    def __enter__(self):
        self.orig = kd.read_board, kd.read_actor, kd.spell_levels, kd.read_target
        kd.read_board = lambda b: self.units
        kd.read_actor = lambda b: self.actor
        kd.spell_levels = lambda b, i: self.levels
        # The target cursor starts on the foe the game offers: the first enemy listed.
        kd.read_target = lambda b: next(((u.col, u.row) for u in self.units if u.enemy), (0, 0))
        return self

    def __exit__(self, *exc):
        kd.read_board, kd.read_actor, kd.spell_levels, kd.read_target = self.orig


def make(party_roles=None) -> tuple[ab.AutoBattle, FakeBridge]:
    fb = FakeBridge()
    return ab.AutoBattle(fb, say=lambda _t: None, memory=roles.Memory(),
                         party_roles=party_roles or {0: "fighter", 1: "fighter", 2: "fighter"}), fb


def test_turn_choices() -> None:
    res = ab.Result("")
    with World(NEXT_TO):
        # A fresh menu on Action with the enemy in reach: Action, Attack, target.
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
        bot.blocked, bot.actor = True, 1  # the same character as before the cancel
        bot.turn(kd.BattleMenu(4, kd.ACTION, True), res)
        assert fb.pressed == [("down",), ("down",)], fb.pressed


def test_moves() -> None:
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
    # Koudelka on c1 could step up to c2 between the two and reach it.
    assert kd.plan_move(s8[0], s8) == ((0, -2), ["up"])
    # Paths go around units: Edward at b1 boxed by Koudelka at c1 and James at b2 has to go via a1.
    boxed = [U(0, "Koudelka", False, (9, 9), 0, -3), U(1, "Edward", False, (9, 9), -1, -3),
             U(2, "James", False, (9, 9), -1, -2), U(3, "Enemy 1", True, (9, 9), -1, 3)]
    assert kd.paths(boxed[1], boxed)[(-2, -1)] == ["left", "up", "up"]
    # No conscious foe: nowhere to go.
    assert kd.plan_move(start[1], start[:3] + [U(3, "Enemy 1", True, (0, 9), 0, 3)]) is None
    # A tank picks, among equally close squares, the one in front of the ally it guards. Edward on e1, Koudelka on
    # d1, the enemy far left on a7: b..e squares four away tie; alone he takes the shortest walk (e3), guarding he
    # stands in front of her (d3).
    tank = [U(0, "Koudelka", False, (9, 9), 1, -3), U(1, "Edward", False, (9, 9), 2, -3),
            U(3, "Enemy 1", True, (9, 9), -2, 3)]
    assert kd.plan_move(tank[1], tank)[0] == (2, -1)
    assert kd.plan_move(tank[1], tank, guard=[tank[0]])[0] == (1, -1)


def test_move_turn() -> None:
    res = ab.Result("")
    far = [U(1, "Edward", False, (900, 900), -1, -3), U(3, "Enemy 1", True, (9, 9), -1, 1)]
    with World(far) as w:
        bot, fb = make()
        # On Action with the enemy out of reach: one step down to Move, then read again.
        bot.turn(kd.BattleMenu(1, kd.ACTION, True), res)
        assert fb.pressed == [("down",)] and bot.want_move == ["up", "up", "up"], (fb.pressed, bot.want_move)
        fb.pressed.clear()
        # On Move: confirm, walk the path, confirm.
        bot.turn(kd.BattleMenu(1, kd.MOVE, True), res)
        assert fb.pressed == [("cross",), ("up",), ("up",), ("up",), ("cross",)] and res.moves == 1, fb.pressed
        fb.pressed.clear()
        # Back on Action after the walk (now next to it): attack, not another move.
        w.units = [U(1, "Edward", False, (900, 900), -1, 0), U(3, "Enemy 1", True, (9, 9), -1, 1)]
        bot.turn(kd.BattleMenu(2, kd.ACTION, True), res)
        assert fb.pressed == [("cross",)] * 3, fb.pressed
        # The cursor wasn't on Move when the move was due: drop it and decide again, never confirm the wrong entry.
        w.units = far
        bot, fb = make()
        bot.turn(kd.BattleMenu(1, kd.ACTION, True), res)
        fb.pressed.clear()
        bot.turn(kd.BattleMenu(1, kd.ACTION, True), res)
        assert fb.pressed == [] and bot.want_move is None
        # A mage (Koudelka) with no MP doesn't walk up; nothing in reach, so she waits.
        w.actor, w.units = 0, [U(0, "Koudelka", False, (900, 900), 0, -3), U(3, "Enemy 1", True, (9, 9), -1, 1)]
        bot, fb = make({0: "mage"})
        bot.out_of = {"High Listel", "Listel"}  # an empty bag
        bot.turn(kd.BattleMenu(1, kd.ACTION, True), res)
        assert fb.pressed == [("down",), ("down",)], fb.pressed
        # With a High Listel in the bag she drinks it instead.
        bot, fb = make({0: "mage"})
        used = []
        bot.use_item = lambda item, sq: used.append((item, sq)) or "used"
        bot.turn(kd.BattleMenu(1, kd.ACTION, True), res)
        assert used == [("High Listel", (0, -3))] and res.items == 1, used


def test_roles() -> None:
    lv = {s: 1 for s in kd.SPELLS}
    K = U(0, "Koudelka", False, (300, 900), 0, -3, (342, 476))
    E = U(1, "Edward", False, (4356, 4356), -1, -2, (52, 52))
    J = U(2, "James", False, (1936, 1936), 1, -2, (324, 324))
    foe = U(3, "Enemy 1", True, (8063, 11664), 0, -1)
    units = [K, E, J, foe]
    mem = roles.Memory()
    # The healer heals Koudelka (33%, over the 30% emergency line where anyone would use a potion).
    p = roles.decide(J, "healer", units, lv, mem, False, set(), set())
    assert (p.kind, p.spell, p.target.name) == ("cast", "Heal", "Koudelka"), p
    # A heal already on its way to her: the healer casts damage instead (MP above half).
    p = roles.decide(J, "healer", units, lv, mem, False, set(), {(0, -3)})
    assert p.kind == "cast" and p.spell in kd.DAMAGE_SPELLS and p.target is foe, p
    # Not tried yet on this kind: the highest level spell gets tried first.
    p = roles.decide(K, "mage", units, dict(lv, Flare=3), mem, False, set(), {(0, -3)})
    assert (p.spell, p.target) == ("Flare", foe), p
    # Flare healed it (the slot 8 spider: 8063 to 9060): never again on that kind.
    assert "healed" in mem.note(roles.kind(foe), "Flare", 8063, 9060)
    assert mem.note(roles.kind(foe), "Flare", 8063, 9100) is None  # said once
    mem.note(roles.kind(foe), "Geyser", 8063, 7603)
    mem.note(roles.kind(foe), "Megalith", 8063, 7592)
    # Known damage per MP beats trying something new: Megalith (471 for 8 MP) over Geyser (460) and untried Tornado.
    p = roles.decide(K, "mage", units, dict(lv, Flare=3), mem, False, set(), {(0, -3)})
    assert p.spell == "Megalith", p
    # Edward's attack healed it: he doesn't attack that kind; the tank with no other foe has nothing to do but wait.
    mem.note(roles.kind(foe), "attack:Edward", 8063, 8200)
    assert roles.decide(E, "tank", units, {}, mem, False, set(), set()).kind == "wait"
    assert roles.decide(E, "tank", units, {}, roles.Memory(), False, set(), set()).kind == "attack"
    # A failed cast (out of range, greyed) isn't tried again on that square this turn.
    p = roles.decide(K, "mage", units, lv, mem, False, {("Megalith", (0, -1))}, {(0, -3)})
    assert p.spell != "Megalith", p
    # Out of MP: a mage with nothing in reach waits.
    dry = U(0, "Koudelka", False, (900, 900), 0, -3, (0, 476))
    assert roles.decide(dry, "mage", [dry, E, J, foe], lv, mem, False, set(), set()).spell == "High Listel"
    assert roles.decide(dry, "mage", [dry, E, J, foe], lv, mem, False, set(), set(), {"High Listel", "Listel"}).kind \
        == "wait"
    # Items. Koudelka at 10% gets a potion at once from anyone, even a tank, before any spell.
    low = U(0, "Koudelka", False, (90, 900), 0, -3, (342, 476))
    p = roles.decide(E, "tank", [low, E, J, foe], lv, mem, False, set(), set())
    assert (p.kind, p.spell, p.target.name) == ("item", "High Potion", "Koudelka"), p
    p = roles.decide(E, "tank", [low, E, J, foe], lv, mem, False, set(), set(), {"High Potion"})
    assert (p.kind, p.spell) == ("item", "Potion"), p
    # None of either in the bag: Edward casts Heal on her; without Heal either, back to his own job.
    no = {"Potion", "High Potion"}
    p = roles.decide(E, "tank", [low, E, J, foe], lv, roles.Memory(), False, set(), set(), no)
    assert (p.kind, p.spell) == ("cast", "Heal"), p
    assert roles.decide(E, "tank", [low, E, J, foe], dict(lv, Heal=0), roles.Memory(), False, set(), set(),
                        no).kind == "attack"  # (a fresh memory: his attack healed it above)
    # A healer with no MP heals with a potion.
    dryJ = U(2, "James", False, (1936, 1936), 1, -2, (0, 324))
    p = roles.decide(dryJ, "healer", [U(0, "Koudelka", False, (500, 900), 0, -3), E, dryJ, foe], lv, mem, False,
                     set(), set())
    assert (p.kind, p.spell, p.target.name) == ("item", "Potion", "Koudelka"), p
    # Nobody hurt, Edward poisoned: the healer cures him.
    sick = U(1, "Edward", False, (4356, 4356), -1, -2, (52, 52), True)
    p = roles.decide(J, "healer", [U(0, "Koudelka", False, (900, 900), 0, -3, (342, 476)), sick, J, foe], lv, mem,
                     False, set(), set())
    assert (p.kind, p.spell, p.target.name) == ("item", "Antidote", "Edward"), p
    p = roles.decide(J, "healer", [U(0, "Koudelka", False, (900, 900), 0, -3), sick, J, foe], lv, mem, False, set(),
                     set(), {"Antidote"})
    assert p.spell == "Panacea", p
    # A foe on 1 HP in reach gets finished before the healer revives anyone (slot 5: it kept killing Koudelka).
    ko = U(0, "Koudelka", False, (0, 900), 0, -3, (342, 476))
    weak = U(3, "Enemy 1", True, (1, 2704), 1, -1)
    p = roles.decide(J, "healer", [ko, E, J, weak], lv, roles.Memory(), False, set(), set())
    assert (p.kind, p.target) == ("attack", weak), p
    # Out of reach, the revive comes first.
    far_weak = U(3, "Enemy 1", True, (1, 2704), 1, 2)
    p = roles.decide(J, "healer", [ko, E, J, far_weak], lv, roles.Memory(), False, set(), set())
    assert (p.kind, p.spell) == ("cast", "Revive"), p
    # Spell cost: doubling per level fits the costs seen on the Magic list.
    assert roles.spell_cost("Flare", 3) == 32 and roles.spell_cost("Heal", 1) == 6 and roles.spell_cost("Megalith", 2) == 16
    # Role settings.
    assert roles.parse_roles(["koudelka=mage", "edward=tank,james=healer"]) == {0: "mage", 1: "tank", 2: "healer"}
    try:
        roles.parse_roles(["edward=wizard"])
        raise AssertionError("bad role accepted")
    except ValueError:
        pass
    import tempfile
    with tempfile.TemporaryDirectory() as td:
        path = Path(td) / "ai_memory.json"
        m1 = roles.Memory(path)
        m1.set_roles({0: "healer", 1: "fighter", 2: "mage"})
        m1.note("hp11664", "Flare", 8063, 9060)
        m2 = roles.Memory(path)
        assert m2.roles() == {0: "healer", 1: "fighter", 2: "mage"} and m2.bad("hp11664", "Flare")
        path.write_text("not json", encoding="utf-8")
        assert roles.Memory(path).roles() == roles.DEFAULT_ROLES  # a broken file falls back to the defaults
def test_attack_target() -> None:
    res = ab.Result("")
    # Two foes in reach of Edward; the game's cursor starts on the healthier one. He goes for the weaker.
    units = [U(1, "Edward", False, (900, 900), 0, -2), U(3, "Enemy 1", True, (5000, 9000), -1, -1),
             U(4, "Enemy 2", True, (300, 9000), 1, -1)]
    with World(units):
        bot, fb = make()
        cursor = [(-1, -1)]
        kd.read_target = lambda b: cursor[0]
        orig_press = fb.press

        def press(steps, wait=True):
            orig_press(steps, wait)
            for st in steps:
                if st.buttons == ("right",):
                    cursor[0] = (1, -1)
        fb.press = press
        bot.turn(kd.BattleMenu(1, kd.ACTION, True), res)
        assert fb.pressed == [("cross",), ("cross",), ("right",), ("cross",)], fb.pressed
        assert cursor[0] == (1, -1)
    p = roles.decide(units[0], "fighter", units, {}, roles.Memory(), False, set(), set())
    assert p.kind == "attack" and p.target.name == "Enemy 2"


def test_cast_turn() -> None:
    res = ab.Result("")
    lv = {sp: 1 for sp in kd.SPELLS}
    K = U(0, "Koudelka", False, (900, 900), 0, -3, (342, 476))
    foe = U(3, "Enemy 1", True, (8063, 11664), 0, -1)
    with World([K, foe], actor=0, levels=lv) as w:
        bot, fb = make({0: "mage"})
        cast = []
        bot.cast = lambda spell, sq: cast.append((spell, sq)) or True
        bot.turn(kd.BattleMenu(1, kd.ACTION, True), res)
        assert cast == [("Flare", (0, -1))] and res.casts == 1 and len(bot.pending) == 1, (cast, bot.pending)
        # Someone else's turn, then Koudelka's again: Flare has landed and the enemy has more HP. Learned.
        w.actor = 1
        bot.turn(kd.BattleMenu(2, kd.WAIT, True), res)
        w.actor, w.units = 0, [K, U(3, "Enemy 1", True, (9060, 11664), 0, -1)]
        cast.clear()
        bot.turn(kd.BattleMenu(3, kd.ACTION, True), res)
        assert bot.memory.bad(roles.kind(foe), "Flare") and cast and cast[0][0] != "Flare", cast
        # A cast that fails (greyed, out of range) is marked and the next choice differs.
        bot2, _ = make({0: "mage"})
        bot2.cast = lambda spell, sq: False
        bot2.turn(kd.BattleMenu(4, kd.ACTION, True), res)
        assert ("Flare", (0, -1)) in bot2.tried


def test_after_battle() -> None:
    orig = kd.find_list, kd.read_state
    try:
        # The "You got items!" list opens a moment after the room is back; one confirm takes the items.
        seen = {"polls": 0, "open": True}

        def find_list(b, count, hint=None):
            seen["polls"] += 1
            return kd.ListMenu(1, 2, 0, True) if count == 2 and seen["open"] and seen["polls"] > 3 else None
        kd.find_list = find_list
        kd.read_state = lambda b: kd.State(game_found=True, scene="field")
        bot, fb = make()
        said = []
        bot.say = said.append
        orig_press = fb.press

        def press(steps, wait=True):
            orig_press(steps, wait)
            if any(st.buttons == ("cross",) for st in steps):
                seen["open"] = False
        fb.press = press
        assert bot.collect() and fb.pressed == [("cross",)] and "Took the items." in said, (fb.pressed, said)
        # A level-up: bonus points are the player's, so nothing is pressed; it waits until the screen is closed.
        scenes = ["level_up"] * 6 + ["field"]
        kd.find_list = lambda b, count, hint=None: None
        kd.read_state = lambda b: kd.State(game_found=True, scene=scenes.pop(0) if len(scenes) > 1 else scenes[0])
        bot, fb = make()
        bot.b.resume = lambda: None
        said = []
        bot.say = said.append
        assert bot.collect() and fb.pressed == [] and any("Level up" in t for t in said), (fb.pressed, said)
    finally:
        kd.find_list, kd.read_state = orig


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
    tests = [test_parse_menu, test_config_buttons, test_turn_choices, test_low_member, test_board, test_moves, test_move_turn, test_roles, test_cast_turn, test_attack_target, test_after_battle]
    for t in tests:
        t()
    print(f"ai_player_test: {len(tests)} tests passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())

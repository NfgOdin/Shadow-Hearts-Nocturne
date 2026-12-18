# Written by NFG.
"""Auto-battle for Koudelka: plays every battle that comes up while you walk around yourself.

Each character plays its role (roles.py): tanks and fighters walk up and attack, healers revive and heal and cast
with spare MP, mages cast damage spells. Anyone heals an ally in an emergency. What each spell and attack did to each
kind of enemy is remembered, and anything that healed an enemy is not used on that kind again. An attack with nothing
in reach (the game then shows a lone target box that confirm won't take) is cancelled after 8 s and the character
waits. Healing, cure and MP items are used too (roles.py). Victory screens are confirmed and the items on the "You got
items!" screen are taken. Level-up screens are left to the player, who spends the bonus points; it carries on once
they're closed. It never changes equipment.

It stops and lets go when a party member's HP drops under the set share and nobody has the MP to heal or a potion left,
when a story scene or movie starts, when a
screen it doesn't know stays up, or after the set number of battles. Touch the controller in a battle and that battle
is yours; it picks up again at the next one.
"""
from __future__ import annotations

import time
from dataclasses import dataclass, field
from typing import Callable

from .bridge import Bridge, GameNotRunning, PlayerTookOver, Step, tap
from . import roles
from .games import koudelka as kd

POLL_FRAMES = 10
STUCK_FRAMES = 900       # 15 s in a battle with no command menu: maybe left in target select, so cancel once
AFTER_ATTACK_FRAMES = 480  # 8 s after our own attack: a real one brings the menu back on Move in about 5 s
STUCK_CANCELS = 4
UNKNOWN_FRAMES = 1200    # 20 s on a screen the reader doesn't know


@dataclass
class Result:
    reason: str
    battles: int = 0
    turns: int = 0
    attacks: int = 0
    moves: int = 0
    casts: int = 0
    items: int = 0
    log: list[str] = field(default_factory=list)


def low_member(st: kd.State, min_hp: float) -> kd.Member | None:
    for m in st.party:
        if m.joined and m.hp[1] > 0 and m.hp[0] < m.hp[1] * min_hp:
            return m
    return None


def can_heal(st: kd.State) -> bool:
    """Someone conscious has the MP for a level 1 Heal, so a low ally can still be healed this battle."""
    return any(m.joined and m.hp[0] > 0 and m.mp[0] >= roles.spell_cost("Heal", 1) for m in st.party)


class AutoBattle:
    def __init__(self, b: Bridge, min_hp: float = 0.25, battles: int = 0, say: Callable[[str], None] = print,
                 memory: roles.Memory | None = None, party_roles: dict[int, str] | None = None):
        self.b = b
        self.min_hp = min_hp
        self.limit = battles
        self.say = say
        self.keys = kd.read_buttons(b)
        self.menu_hint: int | None = None
        self.tried_attack = False   # an attack was tried from the menu that is open now
        self.blocked = False        # this character's attack had no target it could hit: wait instead
        self.attack_pending = False  # attacked, and the menu hasn't come back yet
        self.move_pending = False   # moved, and the menu hasn't come back yet
        self.moved = False          # this character moved this turn
        self.want_move: list[str] | None = None  # presses of the move being set up
        self.actor: int | None = None
        self.memory = memory if memory is not None else roles.Memory()
        self.roles = party_roles if party_roles is not None else self.memory.roles()
        self.tried: set = set()
        self.pending: list[dict] = []   # spells cast and not landed yet
        self.healing: set = set()       # squares a heal or revive is on its way to
        self.attack_hp: dict = {}       # enemy HP before our attack, to see what it did
        self.out_of: set = set()        # items the bag turned out not to have, this battle
        self.in_battle = False
        self.yours = False          # the player took this battle over

    def idle(self, frames: int) -> None:
        if self.b.lockstep:
            self.b.press([Step((), frames)])
        else:
            time.sleep(frames / 60.0)

    def tap(self, key: str, gap: int = 20) -> None:
        self.b.press(tap(self.keys.get(key, key), hold=4, gap=gap))

    def run(self) -> Result:
        res = Result("stopped")
        try:
            while True:
                try:
                    return self._loop(res)
                except PlayerTookOver:
                    if not self.in_battle:
                        res.reason = "you took over"
                        return res
                    # Touched in a battle: that battle is the player's. Wait for the next one.
                    self.yours = True
                    self.say("You took this battle. I'll pick up at the next one.")
        except KeyboardInterrupt:
            res.reason = "stopped with Ctrl+C"
            return res
        finally:
            try:
                self.b.release()
            except Exception:
                pass

    def _loop(self, res: Result) -> Result:
        stuck = unknown = cancels = 0
        while True:
            try:
                st = kd.read_state(self.b)
            except GameNotRunning:
                time.sleep(0.5)
                continue
            if not st.game_found:
                res.reason = "Koudelka isn't loaded (title screen or another game)"
                return res

            if st.scene == "battle":
                unknown = 0
                if not self.in_battle:
                    self.in_battle, self.yours, stuck, cancels = True, False, 0, 0
                    self.pending, self.healing, self.attack_hp, self.actor = [], set(), {}, None
                    self.out_of = set()
                    self.say(f"Battle {res.battles + 1}")
                    self.take_back()
                weak = low_member(st, self.min_hp)
                if weak is not None and not can_heal(st) and set(roles.POTIONS) <= self.out_of:
                    res.reason = (f"{weak.name} is at {weak.hp[0]}/{weak.hp[1]} HP, under {self.min_hp:.0%}. "
                                  "Handing the battle back to you")
                    return res
                if self.yours:
                    self.idle(30)
                    continue
                menu = kd.find_battle_menu(self.b, self.menu_hint)
                if menu is None:
                    self.menu_hint, self.tried_attack = None, False
                    stuck += POLL_FRAMES
                    pending = self.attack_pending or self.move_pending
                    if stuck >= (AFTER_ATTACK_FRAMES if pending else STUCK_FRAMES):
                        cancels += 1
                        if cancels > STUCK_CANCELS:
                            res.reason = "no command menu through five cancels in a row. Handing the battle back to you"
                            return res
                        # Measured: an attack with no target in reach parks on a lone target box that confirm
                        # won't take; cancel goes back to the menu on Action. Wait this turn instead.
                        self.tap("cancel")
                        # A refused move leaves Move mode open the same way: cancel, and attack from where it stands.
                        self.blocked = self.attack_pending
                        self.attack_pending = self.move_pending = False
                        stuck = 0
                    self.idle(POLL_FRAMES)
                    continue
                stuck = cancels = 0
                self.attack_pending = self.move_pending = False
                self.menu_hint = menu.addr
                self.turn(menu, res)
                continue

            if self.in_battle and st.scene == "field":
                self.in_battle = False
                res.battles += 1
                self.say(f"Won battle {res.battles}. {st.line().strip()}")
                if not self.yours and not self.collect():
                    res.reason = "the \"You got items!\" screen didn't close (a full bag?). Over to you"
                    return res
                if self.limit and res.battles >= self.limit:
                    res.reason = f"done: {res.battles} battles"
                    return res
            if st.scene in ("movie", "script"):
                res.reason = "a story scene started. Over to you"
                return res
            if st.scene == "level_up" and not self.yours and self.level_up_screen():
                self.wait_level_up()
                continue
            if st.scene in ("level_up", "unknown") and self.in_battle and not self.yours:
                # Victory screens between the last hit and the room.
                unknown += POLL_FRAMES if st.scene == "unknown" else 0
                if unknown >= UNKNOWN_FRAMES:
                    res.reason = "a screen I don't know stayed up after the battle. Over to you"
                    return res
                self.tap("confirm", gap=26)
                continue
            self.idle(30)

    def collect(self) -> bool:
        """After a won battle, as the room comes back: take the items on the "You got items!" screen, and let the
        player spend bonus points on a level-up screen. Measured on slot 5: the item screen opens about 190 frames
        after the room comes back when the battle dropped something, as a focused 2 item list (Get!, the item) of the
        same widget as the battle menus, and one confirm closes it. Done once 8 s pass with neither. Returns False if
        the item screen stayed open."""
        quiet = presses = 0
        while quiet < 40:
            if self.yours:
                return True
            if kd.read_state(self.b).scene == "level_up" and self.level_up_screen():
                self.wait_level_up()
                quiet = 0
                continue
            if not self.loot_open():
                quiet += 1
                self.idle(12)
                continue
            presses += 1
            if presses > 6:
                return False
            quiet = 0
            self.tap("confirm", gap=40)
            for _ in range(6):
                if not self.loot_open():
                    self.say("Took the items.")
                    break
                self.idle(20)
        return True

    def level_up_screen(self) -> bool:
        """The level-up stat screen, where the player spends bonus points (OK / Cancel). For about 50 frames as the
        room loads, the level-up word reads junk, so it counts only when it is still there 60 frames later."""
        self.idle(60)
        return kd.read_state(self.b).scene == "level_up"

    def wait_level_up(self) -> None:
        """Bonus points are the player's to spend: press nothing, say so, and carry on once the screen is closed."""
        self.say("Level up! Spend the bonus points and press OK; I'll carry on after.")
        while kd.read_state(self.b).scene == "level_up":
            self.idle(30)
        self.b.resume()  # the player's presses on that screen count as a takeover; hand the pad back to auto-battle

    def loot_open(self) -> bool:
        menu = kd.find_list(self.b, 2)
        return menu is not None and menu.focused

    def take_back(self) -> None:
        """At the start of a battle: end a takeover from walking around, once the player's hands are off the pad."""
        for _ in range(20):  # the battle intro runs about 13 s, so up to 10 s for the player to let go
            st = self.b.status()
            if not st.get("player_took_over"):
                return
            if not st.get("player_buttons"):
                self.b.resume()
                return
            self.idle(30)

    def to_cursor(self, count: int, want: int, hint: int | None = None) -> kd.ListMenu | None:
        """Steer the focused list with `count` items to entry `want`, reading back after each step."""
        for _ in range(want + count):
            lst = kd.find_list(self.b, count, hint)
            if lst is None or not lst.focused:
                self.idle(10)
                lst = kd.find_list(self.b, count, hint)
                if lst is None or not lst.focused:
                    return None
            hint = lst.addr
            if lst.cursor == want:
                return lst
            self.b.press(tap("down" if lst.cursor < want else "up", hold=3, gap=16))
        return None

    def back_to_menu(self) -> None:
        """Cancel out of the Action list, Magic list or target select until the command menu has focus again."""
        for _ in range(5):
            menu = kd.find_battle_menu(self.b)
            if menu is not None and menu.focused:
                return
            self.tap("cancel", gap=24)

    def cast(self, spell: str, target: tuple[int, int]) -> bool:
        """From the command menu on Action: cast `spell` on the unit at `target`. False, and back on the command menu,
        when the spell is greyed out or the target can't be reached."""
        self.tap("confirm", gap=24)
        if self.to_cursor(4, kd.MAGIC) is None:
            self.back_to_menu()
            return False
        self.tap("confirm", gap=24)
        if self.to_cursor(len(kd.SPELLS), kd.SPELLS.index(spell)) is None:
            self.back_to_menu()
            return False
        self.tap("confirm", gap=30)
        still = kd.find_list(self.b, len(kd.SPELLS))
        if still is not None and still.focused:  # greyed: not enough MP, or nobody it could work on
            self.back_to_menu()
            return False
        if self.steer(target):
            self.tap("confirm", gap=30)
            return True
        self.back_to_menu()
        return False

    def use_item(self, item: str, target: tuple[int, int]) -> str:
        """From the command menu on Action: use `item` on the unit at `target`. Returns "used", "none" when the bag
        has none, or "failed" (greyed, or the target out of reach); on anything but "used" it is back on the command
        menu. Items work at once."""
        self.tap("confirm", gap=24)
        if self.to_cursor(4, kd.ITEMS) is None:
            self.back_to_menu()
            return "failed"
        self.tap("confirm", gap=30)
        got = kd.find_items(self.b)
        if got is None:
            self.idle(20)
            got = kd.find_items(self.b)
        if got is None:
            self.back_to_menu()
            return "failed"
        lst, ids = got
        want = kd.ITEM_IDS[item]
        if want not in ids:
            self.back_to_menu()
            return "none"
        if self.to_cursor(lst.count, ids.index(want), lst.addr) is None:
            self.back_to_menu()
            return "failed"
        self.tap("confirm", gap=30)
        if kd.find_items(self.b) is not None:  # greyed: can't be used here
            self.back_to_menu()
            return "failed"
        if self.steer(target):
            self.tap("confirm", gap=30)
            return "used"
        self.back_to_menu()
        return "failed"

    def steer(self, target: tuple[int, int]) -> bool:
        """In target select: move the cursor onto `target`, reading its square back after each press."""
        for _ in range(8):
            here = kd.read_target(self.b)
            if here == target:
                return True
            dc, dr = target[0] - here[0], target[1] - here[1]
            axes = [("right" if dc > 0 else "left", abs(dc)), ("up" if dr > 0 else "down", abs(dr))]
            axes.sort(key=lambda t: -t[1])
            moved = False
            for key, n in axes:
                if n == 0:
                    continue
                self.b.press(tap(key, hold=3, gap=24))
                if kd.read_target(self.b) != here:
                    moved = True
                    break
            if not moved:
                return False
        return False

    def attack(self, target: tuple[int, int] | None) -> None:
        """From the command menu on Action: Action, Attack, then the chosen foe if it can be picked, else the one the
        game offers. With nothing in reach the confirm isn't taken and the stuck check cancels it."""
        self.tap("confirm", gap=30)
        self.tap("confirm", gap=30)  # the Action list opens on Attack
        if target is not None:
            self.steer(target)
        self.tap("confirm", gap=30)

    def new_turn(self) -> None:
        self.tried_attack = self.blocked = self.moved = False
        self.want_move = None
        self.tried: set = set()

    def settle(self, actor: int) -> None:
        """A character's turn came round again: its spells from last turn have landed, so see what they did."""
        units = None
        for p in [p for p in self.pending if p["caster"] == actor]:
            self.pending.remove(p)
            self.healing.discard(p["square"])
            if not p["enemy"]:
                continue
            units = units if units is not None else kd.read_board(self.b)
            now = next((u for u in units if u.enemy and u.index == p["index"]), None)
            if now is None:
                continue
            line = self.memory.note(p["kind"], p["spell"], p["hp"], now.hp[0])
            if line:
                self.say(line)

    def check_attack(self) -> None:
        """The menu is back after an attack: did it hurt or heal?"""
        if not self.attack_hp:
            return
        before, self.attack_hp = self.attack_hp, {}
        for u in kd.read_board(self.b):
            if u.enemy and u.index in before:
                k, hp, who = before[u.index]
                if u.hp[0] != hp:
                    line = self.memory.note(k, f"attack:{who}", hp, u.hp[0])
                    if line:
                        self.say(f"{who}'s " + line)

    def decide(self) -> roles.Plan:
        units = kd.read_board(self.b)
        me = next((u for u in units if not u.enemy and u.index == self.actor), None)
        if me is None:
            return roles.Plan("wait", why="can't find whose turn it is")
        role = self.roles.get(self.actor, "fighter")
        if self.blocked:
            self.tried.add("attack")
        plan = roles.decide(me, role, units, kd.spell_levels(self.b, self.actor), self.memory, self.moved,
                            self.tried, self.healing, self.out_of)
        return plan

    def turn(self, menu: kd.BattleMenu, res: Result) -> None:
        if not menu.focused:
            # The Action list is open over the menu: back out of it.
            self.tap("cancel")
            return
        actor = kd.read_actor(self.b)
        if actor != self.actor:
            self.actor = actor
            self.new_turn()
            self.settle(actor)
        self.check_attack()
        if self.want_move is not None:
            if menu.cursor != kd.MOVE:
                self.want_move = None  # the cursor isn't where the move needs it: decide again
                return
            keys, self.want_move = self.want_move, None
            self.tap("confirm", gap=30)
            for key in keys:
                self.b.press(tap(key, hold=3, gap=25))
            self.tap("confirm", gap=30)
            self.moved = self.move_pending = True
            res.moves += 1
            self.idle(60)
            return
        if menu.cursor == kd.ACTION and not self.tried_attack:
            plan = self.decide()
            name = kd.NAMES[self.actor] if self.actor is not None and self.actor < 3 else "?"
            if plan.kind == "move":
                self.say(f"{name}: {plan.why}")
                self.want_move = plan.keys
                self.b.press(tap("down", hold=3, gap=12))
                return  # read it again: confirm only once the cursor is on Move
            if plan.kind == "cast" and plan.target is not None:
                sq = (plan.target.col, plan.target.row)
                if self.cast(plan.spell, sq):
                    self.say(f"{name}: {plan.why}")
                    res.casts += 1
                    if plan.spell in ("Heal", "Revive"):
                        self.healing.add(sq)
                    self.pending.append(dict(caster=self.actor, spell=plan.spell, square=sq,
                                             enemy=plan.target.enemy, index=plan.target.index,
                                             kind=roles.kind(plan.target), hp=plan.target.hp[0]))
                    self.new_turn()  # a spell ends the turn
                    self.idle(30)
                else:
                    self.tried.add((plan.spell, sq))
                    self.tried.add("cast-range")
                return
            if plan.kind == "item" and plan.target is not None:
                sq = (plan.target.col, plan.target.row)
                got = self.use_item(plan.spell, sq)
                if got == "used":
                    self.say(f"{name}: {plan.why}")
                    res.items += 1
                    self.new_turn()  # an item ends the turn
                    self.idle(30)
                elif got == "none":
                    self.out_of.add(plan.spell)
                else:
                    self.tried.add((plan.spell, sq))
                return
            if plan.kind == "attack":
                self.tried_attack = True
                if self.moved:
                    self.moved = False  # moving and attacking are this turn's two commands; the next menu is a new turn
                res.attacks += 1
                self.attack_hp = {u.index: (roles.kind(u), u.hp[0], name)
                                  for u in kd.read_board(self.b) if u.enemy and u.up}
                if plan.target is not None and plan.why:
                    self.say(f"{name}: {plan.why}")
                self.attack(None if plan.target is None else (plan.target.col, plan.target.row))
                self.attack_pending = True
                self.idle(60)
                return
            self.tried_attack = True  # wait
        # Already acted, or Attack had nothing in reach: Wait ends the turn.
        if menu.cursor != kd.WAIT:
            key = "down" if menu.cursor < kd.WAIT else "up"
            for _ in range(abs(kd.WAIT - menu.cursor)):
                self.b.press(tap(key, hold=3, gap=12))
            return  # read it again before confirming, so a missed step never confirms the wrong entry
        self.tap("confirm", gap=30)
        self.new_turn()
        res.turns += 1
        self.idle(30)

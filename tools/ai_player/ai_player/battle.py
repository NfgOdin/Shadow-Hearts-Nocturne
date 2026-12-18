# Written by NFG.
"""Auto-battle for Koudelka: plays every battle that comes up while you walk around yourself.

Each turn: if the command menu opens on Action, Action, Attack, then confirm on the target the game picks (the nearest
in reach). If there is nothing in reach (the game then shows a lone target box that confirm won't take, and it gets
cancelled after 8 s) or the character already acted, Wait. Victory and level-up screens
are confirmed. It never moves characters, uses items or magic, or changes equipment.

It stops and lets go when a party member's HP drops under the set share, when a story scene or movie starts, when a
screen it doesn't know stays up, or after the set number of battles. Touch the controller in a battle and that battle
is yours; it picks up again at the next one.
"""
from __future__ import annotations

import time
from dataclasses import dataclass, field
from typing import Callable

from .bridge import Bridge, GameNotRunning, PlayerTookOver, Step, tap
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
    log: list[str] = field(default_factory=list)


def low_member(st: kd.State, min_hp: float) -> kd.Member | None:
    for m in st.party:
        if m.joined and m.hp[1] > 0 and m.hp[0] < m.hp[1] * min_hp:
            return m
    return None


class AutoBattle:
    def __init__(self, b: Bridge, min_hp: float = 0.25, battles: int = 0, say: Callable[[str], None] = print):
        self.b = b
        self.min_hp = min_hp
        self.limit = battles
        self.say = say
        self.keys = kd.read_buttons(b)
        self.menu_hint: int | None = None
        self.tried_attack = False   # an attack was tried from the menu that is open now
        self.blocked = False        # this character's attack had no target it could hit: wait instead
        self.attack_pending = False  # attacked, and the menu hasn't come back yet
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
                    self.say(f"Battle {res.battles + 1}")
                    self.take_back()
                weak = low_member(st, self.min_hp)
                if weak is not None:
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
                    if stuck >= (AFTER_ATTACK_FRAMES if self.attack_pending else STUCK_FRAMES):
                        cancels += 1
                        if cancels > STUCK_CANCELS:
                            res.reason = "no command menu through five cancels in a row. Handing the battle back to you"
                            return res
                        # Measured: an attack with no target in reach parks on a lone target box that confirm
                        # won't take; cancel goes back to the menu on Action. Wait this turn instead.
                        self.tap("cancel")
                        self.blocked = self.attack_pending
                        self.attack_pending = False
                        stuck = 0
                    self.idle(POLL_FRAMES)
                    continue
                stuck = cancels = 0
                self.attack_pending = False
                self.menu_hint = menu.addr
                self.turn(menu, res)
                continue

            if self.in_battle and st.scene == "field":
                self.in_battle = False
                res.battles += 1
                self.say(f"Won battle {res.battles}. {st.line().strip()}")
                if self.limit and res.battles >= self.limit:
                    res.reason = f"done: {res.battles} battles"
                    return res
            if st.scene in ("movie", "script"):
                res.reason = "a story scene started. Over to you"
                return res
            if st.scene in ("level_up", "unknown") and self.in_battle and not self.yours:
                # Victory and level-up screens between the last hit and the room.
                unknown += POLL_FRAMES if st.scene == "unknown" else 0
                if unknown >= UNKNOWN_FRAMES:
                    res.reason = "a screen I don't know stayed up after the battle. Over to you"
                    return res
                self.tap("confirm", gap=26)
                continue
            self.idle(30)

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

    def turn(self, menu: kd.BattleMenu, res: Result) -> None:
        if not menu.focused:
            # The Action list is open over the menu: back out of it.
            self.tap("cancel")
            return
        if menu.cursor == kd.ACTION and not self.tried_attack and not self.blocked:
            self.tried_attack = True
            res.attacks += 1
            for _ in range(3):  # Action, Attack, the target the game picked
                self.tap("confirm", gap=30)
            self.attack_pending = True
            self.idle(60)
            return
        # Already acted, or Attack had nothing in reach: Wait ends the turn.
        if menu.cursor != kd.WAIT:
            key = "down" if menu.cursor < kd.WAIT else "up"
            for _ in range(abs(kd.WAIT - menu.cursor)):
                self.b.press(tap(key, hold=3, gap=12))
            return  # read it again before confirming, so a missed step never confirms the wrong entry
        self.tap("confirm", gap=30)
        self.tried_attack = self.blocked = False
        res.turns += 1
        self.idle(30)

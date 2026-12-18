# Written by NFG.
"""Party roles and what each character does on its turn in a Koudelka battle, plus what the AI has learned.

Roles:
  tank     walks up first and stands in front of the back line; attacks.
  fighter  walks up to the nearest foe and attacks.
  healer   stays back; revives and heals whoever is lowest; with MP to spare it casts damage spells.
  mage     stays back and casts damage spells; heals only in an emergency.

Everyone heals in an emergency (an ally under 30% HP) when they have the MP, and nobody uses an action that the memory
says healed that kind of enemy. Damage spells nobody has tried on an enemy kind get tried once; after that the spell
that did the most damage for its MP wins.
"""
from __future__ import annotations

import json
from dataclasses import dataclass, field
from pathlib import Path

from .games import koudelka as kd

ROLES = ("tank", "fighter", "healer", "mage")
DEFAULT_ROLES = {0: "mage", 1: "tank", 2: "healer"}  # Koudelka, Edward, James
HEAL_AT = {"healer": 0.6}  # heal an ally under this share of HP; everyone else only in an emergency
EMERGENCY = 0.3
MAGE_RESERVE = 0.5  # a healer keeps this share of its MP for heals before casting damage spells

# MP cost seen on the Magic list: Heal 6 at level 1, Flare 8 at level 1 and 32 at level 3, Megalith 16 at level 2,
# Revive and Reflect 18, Fortify 8. Doubling per level is inferred from those; a greyed spell is caught when cast.
_BASE_COST = {"Heal": 6, "Revive": 18, "Reflect": 18}


def spell_cost(spell: str, level: int) -> int:
    return _BASE_COST.get(spell, 8) * 2 ** max(0, level - 1)


# Items, measured on the player's slot 8 (2026-12-17): they work at once. Potion +500 HP, Listel +40 MP; Antidote
# clears poison. High Potion and High Listel are taken to be the stronger ones (see the research notes).
POTIONS = ("Potion", "High Potion")
FINISH = 0.05  # a foe under this share of its HP counts as one hit from down, until its real hits are known
ETHERS = ("High Listel", "Listel")


def kind(u: kd.Unit) -> str:
    """What the memory files an enemy under: its max HP and max MP, the best stable tags found so far (the name
    field reads as junk). The same monster at another level counts as another kind, which only slows learning."""
    return f"hp{u.hp[1]}mp{u.mp[1]}"


class Memory:
    """What actions did to each kind of enemy, kept between battles in a small JSON file."""

    def __init__(self, path: Path | None = None) -> None:
        self.path = path
        self.data: dict = {"roles": {}, "enemies": {}}
        if path is not None and path.is_file():
            try:
                loaded = json.loads(path.read_text(encoding="utf-8"))
                if isinstance(loaded, dict):
                    self.data.update(loaded)
            except (OSError, ValueError):
                pass

    def save(self) -> None:
        if self.path is None:
            return
        try:
            self.path.parent.mkdir(parents=True, exist_ok=True)
            self.path.write_text(json.dumps(self.data, indent=1, sort_keys=True), encoding="utf-8")
        except OSError:
            pass

    def _entry(self, k: str, action: str) -> dict:
        return self.data["enemies"].setdefault(k, {}).setdefault(action, {})

    def bad(self, k: str, action: str) -> bool:
        return bool(self.data["enemies"].get(k, {}).get(action, {}).get("heals"))

    def damage(self, k: str, action: str) -> float | None:
        e = self.data["enemies"].get(k, {}).get(action, {})
        return e["total"] / e["n"] if e.get("n") else None

    def note(self, k: str, action: str, hp_before: int, hp_after: int) -> str | None:
        """Record one result. Returns a line to tell the player when something was learned."""
        e = self._entry(k, action)
        if hp_after > hp_before:
            first = not e.get("heals")
            e["heals"] = True
            self.save()
            return f"{action} healed that enemy ({hp_before} to {hp_after}); not using it on it again" if first else None
        if hp_after < hp_before:
            e["n"] = e.get("n", 0) + 1
            e["total"] = e.get("total", 0) + hp_before - hp_after
            self.save()
        return None

    def roles(self) -> dict[int, str]:
        out = dict(DEFAULT_ROLES)
        for name, role in self.data.get("roles", {}).items():
            if name in kd.NAMES and role in ROLES:
                out[kd.NAMES.index(name)] = role
        return out

    def set_roles(self, roles: dict[int, str]) -> None:
        self.data["roles"] = {kd.NAMES[i]: r for i, r in roles.items()}
        self.save()


def parse_roles(text: list[str]) -> dict[int, str]:
    """'koudelka=mage edward=tank' (or comma separated) into {0: 'mage', 1: 'tank'}."""
    out: dict[int, str] = {}
    for part in ",".join(text).replace(" ", ",").split(","):
        if not part.strip():
            continue
        name, _, role = part.partition("=")
        names = [n.lower() for n in kd.NAMES]
        name, role = name.strip().lower(), role.strip().lower()
        if name not in names or role not in ROLES:
            raise ValueError(f"'{part}': use koudelka, edward or james = {', '.join(ROLES)}")
        out[names.index(name)] = role
    return out


@dataclass
class Plan:
    kind: str                      # cast, item, move, attack or wait
    spell: str | None = None       # the spell, or the item
    target: kd.Unit | None = None
    keys: list[str] = field(default_factory=list)
    why: str = ""


def _ratio(u: kd.Unit) -> float:
    return u.hp[0] / u.hp[1] if u.hp[1] else 1.0


def decide(me: kd.Unit, role: str, units: list[kd.Unit], levels: dict[str, int], memory: Memory,
           moved: bool, tried: set, healing: set, out_of: set | None = None) -> Plan:
    """This character's next command. `tried` holds what failed this turn ('attack', or (spell or item, square));
    `healing` the squares a heal or revive is already on its way to; `out_of` the items the bag turned out not to
    have this battle."""
    allies = [u for u in units if not u.enemy]
    foes = [u for u in units if u.enemy and u.up]
    mp = me.mp[0]
    out_of = out_of or set()

    def can(spell: str, target: kd.Unit) -> bool:
        lv = levels.get(spell, 0)
        return lv > 0 and mp >= spell_cost(spell, lv) and (spell, (target.col, target.row)) not in tried

    def item(names: tuple[str, ...], target: kd.Unit) -> str | None:
        return next((n for n in names if n not in out_of and (n, (target.col, target.row)) not in tried), None)

    # A foe one hit from going down, in melee reach: finish it before anything else. Spells only land at the caster's
    # next turn, and a nearly dead enemy still hits as hard (measured on slot 5: at 1 HP it knocked Koudelka out
    # from 839 in one blow, twice).
    if "attack" not in tried:
        for f in sorted((f for f in foes if kd.in_melee(me, f)), key=lambda u: u.hp[0]):
            k = kind(f)
            if memory.bad(k, f"attack:{me.name}"):
                continue
            hit = memory.damage(k, f"attack:{me.name}")
            if f.hp[0] <= max(hit or 0, f.hp[1] * FINISH):
                return Plan("attack", target=f, why=f"finish {f.name} ({f.hp[0]} HP)")

    # An ally close to dropping gets an item: it works at once, where Heal lands only at the caster's next turn,
    # after the enemies have had their go.
    for a in sorted((a for a in allies if a.up and _ratio(a) < EMERGENCY), key=_ratio):
        got = item(POTIONS[::-1], a)  # under 30% is 630+ HP short even for Koudelka: the big one first
        if got:
            return Plan("item", got, a, why=f"{got} on {a.name} ({a.hp[0]}/{a.hp[1]})")

    # Bring back the knocked out, then heal whoever is lowest.
    if role == "healer":
        for a in allies:
            if not a.up and (a.col, a.row) not in healing and can("Revive", a):
                return Plan("cast", "Revive", a, why=f"revive {a.name}")
    limit = HEAL_AT.get(role, EMERGENCY)
    hurt = sorted((a for a in allies if a.up and _ratio(a) < limit and (a.col, a.row) not in healing), key=_ratio)
    for a in hurt:
        if can("Heal", a):
            return Plan("cast", "Heal", a, why=f"heal {a.name} ({a.hp[0]}/{a.hp[1]})")
    # No Heal to cast (out of MP or not learned): a potion for the healer's patients.
    if role == "healer":
        for a in hurt:
            got = item(POTIONS, a)
            if got:
                return Plan("item", got, a, why=f"{got} on {a.name} ({a.hp[0]}/{a.hp[1]})")
    if hurt and role == "healer" and not moved:
        got = kd.approach(me, units, (hurt[0].col, hurt[0].row), keep_away=True)
        if got is not None:
            return Plan("move", keys=got[1], why=f"walk toward {hurt[0].name} to heal")

    # The healer cures poison once nobody needs healing.
    if role == "healer":
        for a in allies:
            if a.up and a.poisoned:
                got = item(("Antidote", "Panacea"), a)
                if got:
                    return Plan("item", got, a, why=f"{got} on {a.name} (poisoned)")

    # Damage spells: mages always, healers with MP to spare.
    if foes and (role == "mage" or (role == "healer" and mp > me.mp[1] * MAGE_RESERVE)):
        best = None
        for f in sorted(foes, key=lambda u: u.hp[0]):
            k = kind(f)
            for spell in kd.DAMAGE_SPELLS:
                if memory.bad(k, spell) or not can(spell, f):
                    continue
                dmg = memory.damage(k, spell)
                cost = spell_cost(spell, levels[spell])
                # Known damage per MP first; a spell never tried on this kind comes next, so it gets learned.
                score = (1, dmg / cost) if dmg is not None else (0, levels[spell])
                if best is None or score > best[0]:
                    best = (score, spell, f)
        if best is not None:
            _, spell, f = best
            return Plan("cast", spell, f, why=f"{spell} on {f.name}")
        # A mage that can't afford any spell drinks for MP rather than standing idle.
        if role == "mage" and mp < spell_cost(kd.DAMAGE_SPELLS[0], 1) * 2:
            got = item(ETHERS, me)
            if got:
                return Plan("item", got, me, why=f"{got} for MP ({mp}/{me.mp[1]})")
        if role == "mage" and not moved:
            near = min(foes, key=lambda f: max(abs(f.col - me.col), abs(f.row - me.row)))
            got = kd.approach(me, units, (near.col, near.row), keep_away=True)
            if got is not None and "cast-range" in tried:
                return Plan("move", keys=got[1], why=f"step toward {near.name} to cast")

    # Melee: only on foes this character's attack doesn't heal.
    attack_ok = "attack" not in tried
    usable = [f for f in foes if not memory.bad(kind(f), f"attack:{me.name}")]
    reach = sorted((f for f in usable if kd.in_melee(me, f)), key=lambda f: f.hp[0])
    if attack_ok and reach:
        # The weakest in reach first, to take enemies out of the fight sooner.
        why = f"attack {reach[0].name}" if len(reach) > 1 else ""
        return Plan("attack", target=reach[0], why=why)
    if role in ("tank", "fighter") and not moved and usable:
        guard = [a for a in allies if a.up and a is not me] if role == "tank" else None
        got = kd.plan_move(me, units, guard)
        if got is not None:
            return Plan("move", keys=got[1], why=f"move to {kd.square_name(*got[0])}")
    if attack_ok and role in ("tank", "fighter") and usable:
        return Plan("attack", why="attack (a gun may reach)")
    return Plan("wait", why="nothing useful in reach")

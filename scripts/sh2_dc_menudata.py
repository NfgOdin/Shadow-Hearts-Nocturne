#!/usr/bin/env python3
# Written by NFG.
"""Menu and data fixes for the Director's Cut party and monsters, made from the player's own US and DC discs.

The US release cut or left in Japanese a few things the Director's Cut content needs:

- Library > Monsters lacks monsters 214-223 (the Seven Gods of Luck and the Sea of Woods / Japan foes the DC adds).
- Personal > Profile still shows Lenny and Veronica in Japanese, though the US Library has official English for both.
- The attacks of those ten monsters all show "Unknown".
- Help has no pages for Lenny's and Veronica's special abilities, so the Personal screen's heading for their skill
  page shows an unrelated Help title.
- Accessory 34, Carla's thank-you gift in Florence, is named "Unknown" with no text (it has no effects in either version).
- Accessory 53, a prize in Jimote's treasure-chest game, is also "Unknown" with no text, though it works (more Soul
  Energy). The DC names it.
- Lenny's and Veronica's battle skills (and Nicolai's Divine Light) have "Unknown" names or help lines, and their
  battle commands read "Clow" and "Panish", both with the help line "Unknown".
- The party and cutscene name lists call Lenny "Rene", though the US Library names him Lenny.
- Item 41, the Azure Orb, has no note or explanation, and key item 103, the Noble Thief Soul, has no name at all.
- Costume 10, the Beautiful Fool, has no costume record, name, note or Change Dress page in the US. The DC's Mr. Meiyuan
  card round (see sh2_dc_graft) makes the card, and so Pierre's dress, obtainable.

Files touched: MENU/DAT/CMDMENU.MSD, COMMON/SSHMES.NA (names and notes) and COMMON/SSHDAT.NA (item and skill records).
Every fix checks the bytes it expects first and is skipped on its own if they differ (another release, or already fixed).
English comes from the official US text where the US has it (profile text, 35 of the 43 attack names, paired through
the attack records both versions share), else from the upgrader's translation of the DC's Japanese. The ten Library
monsters are the exception: machine English for their text runs 210-300 characters, but the box holds 7 lines of 24
(the US maximum), so only the first sentence or two survived. They use our own short wording, written to fit, in
LIBRARY_EN.

Formats, as read from the release files:

- CMDMENU.MSD: top chunks, one of which is a table of 14 attachments {u32 offset, u32 id, u32 size}. Attachment 13 is
  the menu text database and ends the file. It is a chain of chunks {u16 type, u8 pointer count, u8, u16, u16 stride,
  u32 count, u32 size}; records follow the 16-byte header, start with `pointer count` u32 pointers relative to the chunk
  and end in fixed fields; strings and other data sit in the chunk's pool after the records.
- SSHMES / SSHDAT: {u32 count, u32 size, count x (char tag[4], u32 offset)}, then the sections. Name sections hold
  18-byte NUL-padded names; note sections are {u32 offsets[n] (the first is 4n), NUL strings}.
"""
from __future__ import annotations

import re
import struct
from typing import Callable, Dict, List, Optional, Sequence, Tuple, Union

ATTACH_MDT = 13


class MenuDataError(ValueError):
    pass


def _cstr(b: bytes, p: int) -> bytes:
    end = b.find(b"\x00", p)
    if end < 0:
        raise MenuDataError("unterminated string at %#x" % p)
    return bytes(b[p:end])


# ---------------------------------------------------------------------------- CMDMENU.MSD text database

class Blob:
    """Binary data for a record pointer, placed at the given offset phase (mod `align`) inside the chunk."""

    def __init__(self, data: bytes, align: int = 16, phase: int = 0) -> None:
        self.data, self.align, self.phase = bytes(data), align, phase


Payload = Union[None, bytes, Blob]


class NewRecord:
    def __init__(self, ptrs: Sequence[Payload], tail: bytes) -> None:
        self.ptrs, self.tail = list(ptrs), bytes(tail)


class MenuDb:
    """CMDMENU.MSD with its text database (attachment 13) open for editing."""

    def __init__(self, raw: bytes) -> None:
        self.raw = bytes(raw)
        self.table = self._attach_table()
        off, _id, size = struct.unpack_from("<III", raw, self.table + 16 + 12 * ATTACH_MDT)
        if off + size != len(raw):
            raise MenuDataError("the text database is not at the end of CMDMENU.MSD")
        self.mdt_off = off
        self.mdt = bytearray(raw[off:])

    def _attach_table(self) -> int:
        o = 0
        while o + 16 <= len(self.raw):
            _ty, _pc, _x, _b, stride, count, nxt = struct.unpack_from("<HBBHHII", self.raw, o)
            if stride == 12 and count > ATTACH_MDT:
                return o
            if nxt == 0:
                break
            o += nxt
        raise MenuDataError("no attachment table in CMDMENU.MSD")

    def chunk(self, ty: int) -> Tuple[int, int, int, int, int]:
        """(offset, pointer count, stride, count, size) of the chunk of type `ty`."""
        o = 0
        while True:
            t, pc, _x, _b, stride, count, nxt = struct.unpack_from("<HBBHHII", self.mdt, o)
            if t == ty:
                return o, pc, stride, count, nxt
            if nxt == 0:
                raise MenuDataError("no chunk %d" % ty)
            o += nxt

    def record(self, ty: int, i: int) -> Tuple[List[int], bytes]:
        o, pc, stride, count, _ = self.chunk(ty)
        if not 0 <= i < count:
            raise MenuDataError("chunk %d has no record %d" % (ty, i))
        r = o + 16 + i * stride
        return list(struct.unpack_from("<%dI" % pc, self.mdt, r)), bytes(self.mdt[r + 4 * pc : r + stride])

    def text(self, ty: int, i: int, k: int) -> bytes:
        return _cstr(self.mdt, self.chunk(ty)[0] + self.record(ty, i)[0][k])

    def rebuild(self, ty: int, plan: Sequence[Union[int, NewRecord]], overrides: Optional[Dict[int, Dict[int, Payload]]] = None,
                fix: Optional[Callable[[int, bytearray], None]] = None) -> None:
        """Rewrite chunk `ty`: `plan` lists the records in their new order, each an old record index or a NewRecord.
        `overrides` maps a new record index to {pointer slot: payload}. Existing pool data keeps its place behind the
        records, new data is appended to the pool, and the chunk's size keeps its phase mod 16 so later chunks stay aligned."""
        o, pc, stride, count, size = self.chunk(ty)
        if size == 0:
            raise MenuDataError("chunk %d is the last one and cannot grow" % ty)
        old_end = 16 + count * stride
        new_end = 16 + len(plan) * stride
        grow = new_end - old_end
        pool = bytearray(self.mdt[o + old_end : o + size])
        added: Dict[bytes, int] = {}

        def put(p: Payload) -> int:
            if p is None:
                return 0
            if isinstance(p, Blob):
                while (new_end + len(pool)) % p.align != p.phase % p.align:
                    pool.append(0)
                at = new_end + len(pool)
                pool.extend(p.data)
                return at
            key = bytes(p) + b"\x00"
            i = pool.find(key)
            while i > 0 and pool[i - 1] != 0:  # only a whole string, not the end of a longer one
                i = pool.find(key, i + 1)
            if i >= 0:
                return new_end + i
            if key not in added:
                added[key] = new_end + len(pool)
                pool.extend(key)
            return added[key]

        out = bytearray()
        for n, item in enumerate(plan):
            if isinstance(item, NewRecord):
                if len(item.ptrs) != pc or len(item.tail) != stride - 4 * pc:
                    raise MenuDataError("new record does not fit chunk %d" % ty)
                ptrs = [put(p) for p in item.ptrs]
                tail = item.tail
            else:
                r = o + 16 + item * stride
                ptrs = [p + grow if p >= old_end else p for p in struct.unpack_from("<%dI" % pc, self.mdt, r)]
                tail = bytes(self.mdt[r + 4 * pc : r + stride])
            for k, p in ((overrides or {}).get(n) or {}).items():
                ptrs[k] = put(p)
            rec = bytearray(struct.pack("<%dI" % pc, *ptrs) + tail)
            if fix:
                fix(n, rec)
            out += rec
        while (new_end + len(pool)) % 16 != size % 16:
            pool.append(0)
        head = bytearray(self.mdt[o : o + 16])
        struct.pack_into("<II", head, 8, len(plan), new_end + len(pool))
        self.mdt[o : o + size] = bytes(head) + bytes(out) + bytes(pool)

    def build(self) -> bytes:
        raw = bytearray(self.raw[: self.mdt_off]) + self.mdt
        struct.pack_into("<I", raw, self.table + 16 + 12 * ATTACH_MDT + 8, len(self.mdt))
        return bytes(raw)


# ---------------------------------------------------------------------------- SSHMES / SSHDAT

class TaggedFile:
    def __init__(self, raw: bytes) -> None:
        n, total = struct.unpack_from("<II", raw, 0)
        if total != len(raw):
            raise MenuDataError("tagged file size does not match its header")
        self.tags = [bytes(raw[8 + 8 * i : 12 + 8 * i]) for i in range(n)]
        offs = [struct.unpack_from("<I", raw, 12 + 8 * i)[0] for i in range(n)] + [total]
        self.head = bytes(raw[: offs[0]])
        self.secs = [bytearray(raw[offs[i] : offs[i + 1]]) for i in range(n)]

    def sec(self, tag: bytes, nth: int = 0) -> bytearray:
        hits = [s for t, s in zip(self.tags, self.secs) if t == tag]
        if len(hits) <= nth:
            raise MenuDataError("no section %r #%d" % (tag, nth))
        return hits[nth]

    def build(self) -> bytes:
        head = bytearray(self.head)
        off = len(head)
        body = bytearray()
        for i, s in enumerate(self.secs):
            s += bytes(-len(s) % 4)
            struct.pack_into("<I", head, 12 + 8 * i, off + len(body))
            body += s
        struct.pack_into("<I", head, 4, len(head) + len(body))
        return bytes(head + body)


def name18(sec: bytes, i: int) -> bytes:
    return bytes(sec[18 * i : 18 * i + 18]).split(b"\x00")[0]


def add_name18(sec: bytearray, text: str) -> int:
    """Append an 18-byte name after the last whole one (a section may end in padding)."""
    raw = text.encode("ascii")
    if len(raw) > 17:
        raise MenuDataError("name too long: %r" % text)
    n = len(sec) // 18
    del sec[18 * n :]
    sec += raw + bytes(18 - len(raw))
    return n


def add_note(sec: bytearray, text: str) -> int:
    n = struct.unpack_from("<I", sec, 0)[0] // 4
    offs = [struct.unpack_from("<I", sec, 4 * i)[0] for i in range(n)]
    pool = bytes(sec[4 * n :])
    end = max(pool.index(b"\x00", o - 4 * n) + 1 for o in offs) if offs else 0
    new = struct.pack("<%dI" % (n + 1), *([o + 4 for o in offs] + [4 * (n + 1) + end]))
    sec[:] = new + pool[:end] + text.encode("ascii") + b"\x00"
    return n


# ---------------------------------------------------------------------------- text fitting

def fit(text: str, width: int, lines: int) -> str:
    """Word-wrap to `lines` lines of `width` columns joined by `$`. Text that is too long ends at the last sentence
    that fits, or else at the last whole word."""
    words = text.replace("$", " ").split()

    def wrap(ws: List[str]) -> List[str]:
        out: List[str] = []
        for w in ws:
            while len(w) > width:
                out.append(w[:width])
                w = w[width:]
            if out and len(out[-1]) + 1 + len(w) <= width:
                out[-1] += " " + w
            else:
                out.append(w)
        return out

    rows = wrap(words)
    if len(rows) <= lines:
        return "$".join(rows) or "..."
    for cut in range(len(words) - 1, 0, -1):
        if re.search(r"[.!?]$", words[cut - 1]) and len(wrap(words[:cut])) <= lines:
            return "$".join(wrap(words[:cut]))
    cut = len(words)
    while cut > 1 and len(wrap(words[:cut] + ["..."])) > lines:
        cut -= 1
    return "$".join(wrap(words[:cut] + ["..."]))


def prose(raw: bytes) -> bytes:
    """Japanese menu text without its fixed line breaks (`$` is never a Shift-JIS trail byte), for translating."""
    return raw.replace(b"$", b"")


# ---------------------------------------------------------------------------- the fixes

LIBRARY_CHUNK, NPC_CHUNK, HELP_CHUNK, PROFILE_CHUNK, ACCESSORY_CHUNK, COSTUME_CHUNK = 22, 21, 19, 63, 12, 17
ITEM_CHUNK, KEY_CHUNK = 13, 23
DC_MONSTERS = range(214, 224)
DC_ATTACKS = range(481, 524)
UNKNOWN_SKILL_NAME = 37  # also used by other cut content: it stays "Unknown"
ATTACK_GROUP = 0x19
GIFT_ACCESSORY = 34
GIFT_NAME = "Carla's Keepsake"
GIFT_NOTE = "Carla's thanks for the magnolia. No effect."
GIFT_EXPLAIN = ("A small keepsake Carla gave you for bringing her the Adriatic Magnolia. It is nice to look at, "
                "but it does nothing in battle.")
EARRING_ACCESSORY = 53
EARRING_NAME = "Yamabushi Earring"
EARRING_NOTE = "Soul Energy earned increases 20%."
EARRING_EXPLAIN = ("Mountain ascetics wear these when they drive out evil spirits. The rock salt inside soaks up a "
                   "spirit's power, so the wearer earns more Soul Energy.")
FOOL_COSTUME = 10
FOOL_NAME = "Beautiful Fool"
FOOL_NOTE = "Cornelia's dress. Non-class. Weakens all elements."
FOOL_PAGE = ("Sometimes a designer gives up comfort to chase impact. Only a real dandy who accepts that risk "
             "gets to wear this dress.")
CLOTH_RECORD = 12  # {u16 id, u16 name, u16 model, u16, u16 note, u16}; a zero u32 ends the list
PROFILES = ((12, 4), (13, 9))  # Personal > Profile record -> Library > People record (Lenny, Veronica)
SKILL_RECORD = 64  # party skill records (SKIL groups 1-23): u16 name at +2, u16 help line at +62
# (group, record): (US name it must have, US help line it must have, new name or None, new help line)
PARTY_SKILLS = {
    (11, 2): (b"Divine Light", b"Unknown", None, "Light Class Special Damage. Circular, medium/4 hits/%i86"),
    (12, 0): (b"Iron Clow", b"Unkown", "Iron Claw", "Non-class Physical Damage. Single/5 hits/%i97"),
    (13, 0): (b"Unknown", b"Unknown", "Heal", "Recovers Status and Ring Abnormalities for one ally."),
    (13, 1): (b"Unknown", b"Unknown", "Hail Beak", "Water Class Special Damage. Piercing, small/2 hits/%i70"),
    (13, 2): (b"Unknown", b"Unknown", "Stun Perfume", "Water Special Dmg. + Paralysis. Circ., medium/10 hits/%i70"),
}
LENNY_PC, LENNY_NPC = 12, 4  # PC_N / DEMO name index, Library > People record with his official English name
BATTLE_COMMANDS = {22: (b"Clow", "Iron Claw"), 23: (b"Panish", "Punishment")}  # SSHMES BM_I names
COMMAND_RECORD = 8  # BTL_ records: u16 id, u16 name (BM_I), u16 help line (BM_N), u16 0xFFFF
COMMAND_HELP = {  # BTL_ record: (name index it must have, help line in our own words)
    24: (22, "Attack with Lenny's iron claw."),
    25: (23, "Use Aroma Oils and magic to bring pain or healing."),
}
ITEM_RECORD, AZURE_ORB = 48, 41  # ITEM records: u16 id, u16 name, ..., s16 note at +34
AZURE_NOTE = "A pale blue orb with a faint glow."
AZURE_EXPLAIN = ("A strange orb that drinks in Malice. It glows a soft pale blue, but turns blood red as it "
                 "absorbs Malice.")
KEY_RECORD, NOBLE_SOUL = 16, 103  # KEYI records: u16 id, u16 name, 4 x u16, u32 note
NOBLE_NAME = "Noble Thief Soul"
NOBLE_NOTE = "The tools of a famous gentleman thief."
NOBLE_EXPLAIN = ("The working tools of Louis Mandrin, the 18th century outlaw hero of France. They are over a "
                 "hundred years old, and his descendants have kept them with care.")

# Library > Monsters note (1 line of 56) and text (7 lines of 24) for the ten DC monsters, in our own words. Each one
# fits its box whole; fit() leaves it unchanged (tests check that).
LIBRARY_EN: Dict[int, Tuple[str, str]] = {
    223: ("A demon formed when a girl and a crow melted together.",
          "A girl and a crow given to a dark god fused into this demon. It drinks human bodily fluids. It turns into a fair woman or a ram at whim, but keeps its claws."),
    222: ("A greater demon that absorbs humans to extend its life.",
          "A demon of high rank in the demon world. Absorbing people lets it live for millennia. Many famous people who died strangely live on in its flesh."),
    221: ("A two-headed snake with a deadly fang and a curing fang.",
          "A two-headed viper of Ethiopian lore. Its right head's bite always kills, but if the victim begs for mercy, the left head bites to cure it."),
    220: ("A faithful guard dog in the service of a dark god.",
          "A dark god's loyal hound, flayed long ago for betraying the high god. Fresh water harms it, so it lives in the sea, burned by salt every day."),
    219: ("A maggot spirit born from an executed villain's corpse.",
          "Maggot spirits from the corpse of Tsunemoto, a villain executed 400 years ago. Millions poured out at once and buried the execution ground."),
    218: ("A god of pestilence who spreads every kind of plague.",
          "A god who spreads smallpox and other plagues. It can also cure any disease, and wants wine and women in return for healing what it spread."),
    217: ("The vengeful ghost of a foot soldier, bound to a fly.",
          'A slain foot soldier\'s soul inside a fly that feeds on corpses. It wails "Itsumade..." over its unburied body. If it sees you, it haunts you until put to rest.'),
    216: ("An ant grown huge after gaining spiritual power.",
          "A creature that lives for centuries and takes any form is a Futsutachi. This ant nearly burned under a magnifying glass, and grew huge to eat people."),
    215: ("An Indian demon that lives inside the brains of cattle.",
          "A demon that nests in a cow's brain and rules its body. Driven from India for defiling a sacred animal, it works its cows past their limits."),
    214: ("Gods of fortune twisted by Malice.",
          "Falling Malice filled the Seven Gods of Luck and made them demons, their seven blessings now seven curses. If they lose all reason, Malice floods Japan."),
}


def _first_id(tail: bytes) -> int:
    return struct.unpack_from("<h", tail, 2)[0]


def _attack_names(dat: TaggedFile) -> List[int]:
    sk = dat.sec(b"SKIL")
    off, cnt = struct.unpack_from("<II", sk, ATTACK_GROUP * 8)
    return [struct.unpack_from("<H", sk, off + i * 0x20 + 2)[0] for i in range(cnt)]


class Sources:
    def __init__(self, us_cmd: bytes, dc_cmd: bytes, us_mes: bytes, us_dat: bytes, dc_mes: bytes, dc_dat: bytes) -> None:
        self.us_cmd, self.dc_cmd = MenuDb(us_cmd), MenuDb(dc_cmd)
        self.us_mes, self.us_dat = TaggedFile(us_mes), TaggedFile(us_dat)
        self.us_mes_raw, self.us_dat_raw = bytes(us_mes), bytes(us_dat)
        self.dc_mes, self.dc_dat = TaggedFile(dc_mes), TaggedFile(dc_dat)

    def dc_library(self) -> List[Tuple[int, List[int], bytes]]:
        count = self.dc_cmd.chunk(LIBRARY_CHUNK)[3]
        return [(i,) + self.dc_cmd.record(LIBRARY_CHUNK, i) for i in range(count)]

    def gods_attacks(self) -> Dict[int, bytes]:
        """DC attacks with no US twin: their Japanese names."""
        dc = _attack_names(self.dc_dat)
        names = self.dc_mes.sec(b"SKIL")
        pairs = self.attack_pairs()
        return {a: name18(names, dc[a]) for a in DC_ATTACKS if a not in pairs}

    def attack_pairs(self) -> Dict[int, int]:
        """DC attack -> official US name index, through the attack records both versions name alike."""
        us, dc = _attack_names(self.us_dat), _attack_names(self.dc_dat)
        seen: Dict[int, set] = {}
        for i in range(min(len(us), len(dc))):
            if i not in DC_ATTACKS and us[i] != UNKNOWN_SKILL_NAME:
                seen.setdefault(dc[i], set()).add(us[i])
        return {a: next(iter(seen[dc[a]])) for a in DC_ATTACKS if a < len(dc) and len(seen.get(dc[a], ())) == 1}


def lines_needed(src: Sources) -> List[bytes]:
    """Every Japanese line the fixes translate, as they will be looked up."""
    out: List[bytes] = []
    for _i, ptrs, tail in src.dc_library():
        if _first_id(tail) in DC_MONSTERS and _first_id(tail) not in LIBRARY_EN:
            o = src.dc_cmd.chunk(LIBRARY_CHUNK)[0]
            out += [prose(_cstr(src.dc_cmd.mdt, o + ptrs[1])), prose(_cstr(src.dc_cmd.mdt, o + ptrs[2]))]
    out += list(src.gods_attacks().values())
    count = src.dc_cmd.chunk(HELP_CHUNK)[3]
    for i in range(src.us_cmd.chunk(HELP_CHUNK)[3], count):
        out += [src.dc_cmd.text(HELP_CHUNK, i, 0), prose(src.dc_cmd.text(HELP_CHUNK, i, 1))]
    return [b for b in out if any(c >= 0x80 for c in b)]


def build(src: Sources, translate: Callable[[bytes], str]) -> Tuple[Dict[str, bytes], List[str], List[str]]:
    """Returns ({disc path: new file}, fixes applied, fixes skipped with the reason)."""
    cmd, mes, dat = src.us_cmd, src.us_mes, src.us_dat
    done: List[str] = []
    skipped: List[str] = []

    def step(name: str, fn: Callable[[], None]) -> None:
        snap = (bytes(cmd.mdt), [bytes(s) for s in mes.secs], [bytes(s) for s in dat.secs])
        try:
            fn()
            done.append(name)
        except (MenuDataError, struct.error, ValueError, IndexError, KeyError) as exc:
            cmd.mdt[:] = snap[0]
            mes.secs = [bytearray(s) for s in snap[1]]
            dat.secs = [bytearray(s) for s in snap[2]]
            skipped.append("%s: %s" % (name, exc))

    def library() -> None:
        _o, _pc, stride, count, _ = cmd.chunk(LIBRARY_CHUNK)
        dco = src.dc_cmd.chunk(LIBRARY_CHUNK)[0]
        us_ids = [_first_id(cmd.record(LIBRARY_CHUNK, i)[1]) for i in range(count)]
        if any(m in us_ids for m in DC_MONSTERS):
            raise MenuDataError("the Library already lists them")
        plan: List[Union[int, NewRecord]] = []
        us_next = 0
        for _i, ptrs, tail in src.dc_library():
            mid = _first_id(tail)
            if mid in DC_MONSTERS:
                dm = src.dc_cmd.mdt
                if mid in LIBRARY_EN:
                    note, text = LIBRARY_EN[mid][0], fit(LIBRARY_EN[mid][1], 24, 7)
                else:
                    note = fit(translate(prose(_cstr(dm, dco + ptrs[1]))), 56, 1)
                    text = fit(translate(prose(_cstr(dm, dco + ptrs[2]))), 24, 7)
                view = Blob(dm[dco + ptrs[3] : dco + ptrs[3] + 16], 16, ptrs[3] % 16)
                motions = [_cstr(dm, dco + p) for p in ptrs[4:]]
                plan.append(NewRecord([b"", note.encode(), text.encode(), view] + motions, tail))
            else:
                if us_next >= count or us_ids[us_next] != mid:
                    raise MenuDataError("the US Library is not in the DC's order at monster %d" % mid)
                plan.append(us_next)
                us_next += 1
        if us_next != count:
            raise MenuDataError("the US Library has monsters the DC does not")
        cmd.rebuild(LIBRARY_CHUNK, plan, fix=lambda n, rec: struct.pack_into("<H", rec, stride - 2, n))

    def help_pages() -> None:
        us_n = cmd.chunk(HELP_CHUNK)[3]
        dc_n = src.dc_cmd.chunk(HELP_CHUNK)[3]
        if dc_n <= us_n:
            raise MenuDataError("no Help pages to add")
        plan: List[Union[int, NewRecord]] = list(range(us_n))
        for i in range(us_n, dc_n):
            ptrs, tail = src.dc_cmd.record(HELP_CHUNK, i)
            title = fit(translate(src.dc_cmd.text(HELP_CHUNK, i, 0)), 30, 1)
            body = fit(translate(prose(src.dc_cmd.text(HELP_CHUNK, i, 1))), 40, 8)
            rest = [src.dc_cmd.text(HELP_CHUNK, i, k) if p else None for k, p in enumerate(ptrs)][2:]
            if any(r and any(c >= 0x80 for c in r) for r in rest):
                raise MenuDataError("Help page %d has more Japanese pages" % i)
            plan.append(NewRecord([title.encode(), body.encode()] + rest, tail))
        cmd.rebuild(HELP_CHUNK, plan)

    def profiles() -> None:
        count = cmd.chunk(PROFILE_CHUNK)[3]
        over: Dict[int, Dict[int, Payload]] = {}
        for prof, npc in PROFILES:
            if not any(c >= 0x80 for c in cmd.text(PROFILE_CHUNK, prof, 0)):
                raise MenuDataError("profile %d is not in Japanese" % prof)
            name, long1, long2 = (cmd.text(NPC_CHUNK, npc, k) for k in (0, 6, 7))
            if any(c >= 0x80 for c in name + long1 + long2) or not long1:
                raise MenuDataError("Library person %d has no English" % npc)
            over[prof] = {0: name, 1: name, 4: long1, 5: long2}
        cmd.rebuild(PROFILE_CHUNK, list(range(count)), overrides=over)

    def attack_names() -> None:
        sk = dat.sec(b"SKIL")
        off, cnt = struct.unpack_from("<II", sk, ATTACK_GROUP * 8)
        if cnt <= DC_ATTACKS[-1]:
            raise MenuDataError("the US has fewer monster attacks")
        if any(struct.unpack_from("<H", sk, off + a * 0x20 + 2)[0] != UNKNOWN_SKILL_NAME for a in DC_ATTACKS):
            raise MenuDataError("the attacks already have names")
        pairs = src.attack_pairs()
        names = mes.sec(b"SKIL")
        new: Dict[bytes, int] = {}
        for a, jp in src.gods_attacks().items():
            if jp not in new:
                new[jp] = add_name18(names, fit(translate(jp), 17, 1))
            pairs[a] = new[jp]
        for a in DC_ATTACKS:
            struct.pack_into("<H", sk, off + a * 0x20 + 2, pairs[a])

    def name_accessory(a: int, name: str, note: str, explain: str, effects: Optional[int]) -> None:
        """Name an accessory the US left as "Unknown" with no note or explanation. `effects` is the effect count it
        must have (None: any)."""
        acs = dat.sec(b"ACS_")
        r = a * 44
        names = mes.sec(b"ACS_")
        if (struct.unpack_from("<H", acs, r)[0] != a
                or (effects is not None and struct.unpack_from("<I", acs, r + 0xC)[0] != effects)
                or struct.unpack_from("<h", acs, r + 0x28)[0] != -1
                or name18(names, struct.unpack_from("<H", acs, r + 2)[0]) != b"Unknown"):
            raise MenuDataError("accessory %d is not unnamed" % a)
        if cmd.text(ACCESSORY_CHUNK, a, 1):
            raise MenuDataError("accessory %d already has an explanation" % a)
        struct.pack_into("<H", acs, r + 2, add_name18(names, name))
        struct.pack_into("<h", acs, r + 0x28, add_note(mes.sec(b"ACS_", 1), note))
        cmd.rebuild(ACCESSORY_CHUNK, list(range(cmd.chunk(ACCESSORY_CHUNK)[3])),
                    overrides={a: {1: fit(explain, 40, 4).encode()}})

    def gift() -> None:
        name_accessory(GIFT_ACCESSORY, GIFT_NAME, GIFT_NOTE, GIFT_EXPLAIN, 0)

    def earring() -> None:
        name_accessory(EARRING_ACCESSORY, EARRING_NAME, EARRING_NOTE, EARRING_EXPLAIN, None)

    def fool_costume() -> None:
        us_cl, dc_cl = dat.sec(b"CLOT"), src.dc_dat.sec(b"CLOT")
        n = FOOL_COSTUME
        end = n * CLOTH_RECORD
        if bytes(us_cl[end:]) != bytes(4) or len(dc_cl) < end + CLOTH_RECORD + 4:
            raise MenuDataError("the US costume list is not costumes 0-%d" % (n - 1))
        if any(struct.unpack_from("<H", us_cl, i * CLOTH_RECORD)[0] != i for i in range(n)):
            raise MenuDataError("the US costume list is out of order")
        rec = bytearray(dc_cl[end : end + CLOTH_RECORD])
        if struct.unpack_from("<H", rec, 0)[0] != n:
            raise MenuDataError("the DC has no costume %d" % n)
        names, notes = mes.sec(b"CLOT"), mes.sec(b"CLOT", 1)
        if len(names) // 18 != n or struct.unpack_from("<I", notes, 0)[0] // 4 != n:
            raise MenuDataError("the US costume names or notes are not 0-%d" % (n - 1))
        page = cmd.record(COSTUME_CHUNK, n)[0]
        if cmd.text(COSTUME_CHUNK, n, 1) or not page[4] or cmd.text(COSTUME_CHUNK, n, 4):
            raise MenuDataError("costume %d already has a Change Dress page" % n)
        face = src.dc_cmd.text(COSTUME_CHUNK, n, 4)
        if not re.fullmatch(rb"[a-z0-9]{1,8}", face):
            raise MenuDataError("the DC's costume %d page has no face tag" % n)
        struct.pack_into("<H", rec, 2, add_name18(names, FOOL_NAME))
        struct.pack_into("<H", rec, 8, add_note(notes, FOOL_NOTE))
        us_cl[end:] = bytes(rec) + bytes(4)
        cmd.rebuild(COSTUME_CHUNK, list(range(cmd.chunk(COSTUME_CHUNK)[3])),
                    overrides={n: {1: fit(FOOL_PAGE, 24, 7).encode(), 4: face}})

    def find_or_add_name(sec: bytearray, text: str) -> int:
        for i in range(len(sec) // 18):
            if name18(sec, i) == text.encode("ascii"):
                return i
        return add_name18(sec, text)

    def party_skills() -> None:
        sk, names, notes = dat.sec(b"SKIL"), mes.sec(b"SKIL"), mes.sec(b"SKIL", 1)
        n_notes = struct.unpack_from("<I", notes, 0)[0] // 4
        at: Dict[Tuple[int, int], int] = {}
        for (g, i), (old_name, old_note, _n, _h) in PARTY_SKILLS.items():
            off, cnt = struct.unpack_from("<II", sk, g * 8)
            if i >= cnt:
                raise MenuDataError("skill group %d has no record %d" % (g, i))
            r = off + i * SKILL_RECORD
            name_i, note_i = struct.unpack_from("<H", sk, r + 2)[0], struct.unpack_from("<H", sk, r + 62)[0]
            if (name18(names, name_i) != old_name or note_i >= n_notes
                    or _cstr(notes, struct.unpack_from("<I", notes, 4 * note_i)[0]) != old_note):
                raise MenuDataError("skill %d/%d is not the US's %s" % (g, i, old_name.decode()))
            at[(g, i)] = r
        for key, (_o, _p, new_name, help_line) in PARTY_SKILLS.items():
            if new_name:
                struct.pack_into("<H", sk, at[key] + 2, find_or_add_name(names, new_name))
            struct.pack_into("<H", sk, at[key] + 62, add_note(notes, help_line))

    def lenny_name() -> None:
        name = cmd.text(NPC_CHUNK, LENNY_NPC, 0).split(b" ")[0]  # "Lenny Curtis"
        if not re.fullmatch(rb"[A-Za-z]{1,17}", name) or name == b"Rene":
            raise MenuDataError("Library person %d has no English name" % LENNY_NPC)
        secs = [s for t, s in zip(mes.tags, mes.secs) if t in (b"PC_N", b"DEMO")]
        if not secs or any(name18(s, LENNY_PC) != b"Rene" for s in secs):
            raise MenuDataError("the party name lists do not say Rene")
        for sec in secs:
            sec[18 * LENNY_PC : 18 * LENNY_PC + 18] = name + bytes(18 - len(name))

    def battle_commands() -> None:
        bm = mes.sec(b"BM_I")
        for i, (old, _new) in BATTLE_COMMANDS.items():
            if name18(bm, i) != old:
                raise MenuDataError("battle command %d is not %r" % (i, old.decode()))
        for i, (_old, new) in BATTLE_COMMANDS.items():
            raw = new.encode("ascii")
            bm[18 * i : 18 * i + 18] = raw + bytes(18 - len(raw))

    def command_help() -> None:
        # The US points both commands at one "Unknown" line. The DC gives Punishment a line of its own.
        commands, notes = dat.sec(b"BTL_"), mes.sec(b"BM_N")
        n_notes = struct.unpack_from("<I", notes, 0)[0] // 4
        for i, (name_i, _text) in COMMAND_HELP.items():
            got_id, got_name, help_i, _ = struct.unpack_from("<4H", commands, COMMAND_RECORD * i)
            if ((got_id, got_name) != (i, name_i) or help_i >= n_notes
                    or _cstr(notes, struct.unpack_from("<I", notes, 4 * help_i)[0]) != b"Unknown"):
                raise MenuDataError("battle command %d does not have the \"Unknown\" help line" % i)
        for i, (_name_i, text) in COMMAND_HELP.items():
            struct.pack_into("<H", commands, COMMAND_RECORD * i + 4, add_note(notes, text))

    def azure_orb() -> None:
        it = dat.sec(b"ITEM")
        r = AZURE_ORB * ITEM_RECORD
        if (struct.unpack_from("<H", it, r)[0] != AZURE_ORB or struct.unpack_from("<h", it, r + 34)[0] != -1
                or name18(mes.sec(b"ITEM"), struct.unpack_from("<H", it, r + 2)[0]) != b"Azure Orb"):
            raise MenuDataError("item %d is not the Azure Orb without a note" % AZURE_ORB)
        if cmd.text(ITEM_CHUNK, AZURE_ORB, 1):
            raise MenuDataError("the Azure Orb already has an explanation")
        struct.pack_into("<h", it, r + 34, add_note(mes.sec(b"ITEM", 1), AZURE_NOTE))
        cmd.rebuild(ITEM_CHUNK, list(range(cmd.chunk(ITEM_CHUNK)[3])),
                    overrides={AZURE_ORB: {1: fit(AZURE_EXPLAIN, 40, 4).encode()}})

    def noble_soul() -> None:
        ki = dat.sec(b"KEYI")
        r = NOBLE_SOUL * KEY_RECORD
        if struct.unpack_from("<HH", ki, r) != (NOBLE_SOUL, 0xFFFF) or struct.unpack_from("<I", ki, r + 12)[0] != 0:
            raise MenuDataError("key item %d is not the unnamed Noble Thief Soul" % NOBLE_SOUL)
        if cmd.text(KEY_CHUNK, NOBLE_SOUL, 1):
            raise MenuDataError("the Noble Thief Soul already has an explanation")
        struct.pack_into("<H", ki, r + 2, add_name18(mes.sec(b"KEYI"), NOBLE_NAME))
        struct.pack_into("<4H", ki, r + 4, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF)
        struct.pack_into("<I", ki, r + 12, add_note(mes.sec(b"KEYI", 1), NOBLE_NOTE))
        cmd.rebuild(KEY_CHUNK, list(range(cmd.chunk(KEY_CHUNK)[3])),
                    overrides={NOBLE_SOUL: {1: fit(NOBLE_EXPLAIN, 40, 4).encode()}})

    # Chunks grow in place; every pointer is chunk-relative, so the order only matters for readability.
    step("Library monsters 214-223", library)
    step("Help pages for Iron Claw and Punishment", help_pages)
    step("Lenny and Veronica profiles", profiles)
    step("DC monster attack names", attack_names)
    step("Carla's gift (accessory 34)", gift)
    step("Yamabushi Earring (accessory 53)", earring)
    step("Beautiful Fool costume (costume 10)", fool_costume)
    step("Lenny and Veronica battle skills", party_skills)
    step("Iron Claw and Punishment battle commands", battle_commands)
    step("Iron Claw and Punishment help lines", command_help)
    step("Lenny's party name", lenny_name)
    step("Azure Orb note and explanation", azure_orb)
    step("Noble Thief Soul (key item 103)", noble_soul)
    files = {
        "MENU/DAT/CMDMENU.MSD": (cmd.build(), cmd.raw),
        "COMMON/SSHMES.NA": (mes.build(), src.us_mes_raw),
        "COMMON/SSHDAT.NA": (dat.build(), src.us_dat_raw),
    }
    return {p: new for p, (new, old) in files.items() if new != old}, done, skipped

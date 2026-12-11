#!/usr/bin/env python3
# Written by NFG.
"""Personal screen titles for Lenny's and Veronica's skill pages, made from the player's own US disc.

The US release never finished these two pages. Their heading plates (MENU/MSD/PERSONAL.MSD, attachment 21, plates 6
and 7) still carry leftover art that reads "Soul Energy" and "Game Over", and the page list names them in Japanese.
The Director's Cut adds the two characters, so the upgrade retitles them "Iron Claw" and "Punishment", matching the
battle commands sh2_dc_menudata names.

No art is shipped. The new plates are put together at upgrade time from letters cut out of other US heading plates
(Items, Crest Magic, Snapshot, Help, Sword Arts, Profile, Status, Album), in the same typeface and colors, with
the dark outline around them rebuilt from how those plates draw it. Every source plate and both target plates are
checked against known hashes first, so another release or an already fixed disc is left alone.

Heading plate format: {u16 w, u16 h, u8 bpp, u8, u8, u8, u32 pixel offset, u32 palette offset}, 8 bpp indices,
a 256-entry RGBA palette in the PS2's CSM1 order, alpha 0-128.
"""
from __future__ import annotations

import hashlib
import struct
from typing import Dict, List, Optional, Sequence, Tuple

PERSONAL = "MENU/MSD/PERSONAL.MSD"
SOURCE_FILES = (PERSONAL, "MENU/MSD/ITEM.MSD", "MENU/MSD/MAGIC.MSD", "MENU/MSD/HELP.MSD")
TITLE_W, TITLE_H = 128, 32
TARGETS = {(21, 6): "Iron Claw", (21, 7): "Punishment"}  # PERSONAL.MSD attachment path -> new title

# Source plates by (file, attachment path). Letters are picked by the order of their bright cores, left to right.
SNAP = (PERSONAL, (20, 0))     # Snapshot
CREST = ("MENU/MSD/MAGIC.MSD", (0,))  # Crest Magic
ITEMS = ("MENU/MSD/ITEM.MSD", (0,))
HELP = ("MENU/MSD/HELP.MSD", (0,))
SWORD = (PERSONAL, (14, 0))    # Sword Arts
PROFILE = (PERSONAL, (23, 0))
STATUS = (PERSONAL, (12, 0))
ALBUM = (PERSONAL, (21, 2))
# (source, cores that make the letter, core of the next letter in that word or None, extra spacing)
Letter = Tuple[Tuple[str, Tuple[int, ...]], Tuple[int, ...], Optional[int], int]
WORDS: Dict[str, List[object]] = {
    "Iron Claw": [(ITEMS, (0,), 1, 0), (CREST, (1,), 2, 1), (SNAP, (6,), 7, 0), (SNAP, (1,), 2, 0), " ",
                  (CREST, (0,), 1, -1), (HELP, (2,), 3, 0), (SNAP, (2,), 3, 0), (SWORD, (1, 2), 3, 0)],
    "Punishment": [(PROFILE, (0,), 1, 0), (STATUS, (4,), 5, 0), (SNAP, (1,), 2, 0), (PROFILE, (5, 6), 7, 0),
                   (SNAP, (4,), 5, 0), (SNAP, (5,), 6, 0), (ALBUM, (5,), None, 1), (HELP, (1,), 2, 0),
                   (SNAP, (1,), 2, 0), (SNAP, (7,), None, 0)],
}
# SHA-1 of each plate as the US release has it (header, pixels and palette).
PLATE_SHA1: Dict[Tuple[str, Tuple[int, ...]], str] = {
    ALBUM: "080ceb51ce06aa8c1df86a372a1d6d1511131892",
    HELP: "82870f9339819b1d54182dc1a4cb9d1b2cc006cb",
    ITEMS: "15daced0cf1837fa35a6bff02b43cf80a43dad0c",
    CREST: "d54777dbb1c15ffa2bd3605f792cafbafa88d7a3",
    STATUS: "f02d436753d62f37b55e523da285d1def4db3902",
    SWORD: "d93e830e56a1ebb15e3b4f36005f8503e92fb630",
    SNAP: "1044cb8b4604b19cf41d963e528cc78be8336156",
    PROFILE: "886d84a2cc4eb0e81c324d3c048f8228cef6bc8c",
    (PERSONAL, (21, 6)): "c9b09890a3f738de7b5e0a323568119397635d60",  # "Soul Energy"
    (PERSONAL, (21, 7)): "7165e010ec455d026e2735e5d49eed94cf4fc99f",  # "Game Over"
}
CORE_LUM, EDGE_LUM, SOLID_ALPHA, HALO_REACH = 130, 40, 64, 6
X_ROWS = range(12, 21)  # rows of the lowercase body, where letter spacing is measured
SPACE, LEFT = 4, 2

# Personal > page list: (record, US name, US description) -> (new name, new description). The strings sit in the
# file's string area right before the first attachment, so the new ones must fit in the bytes the old ones used.
PAGE_LIST_CHUNK = 1
PAGES = {
    18: ("アイアンクロー", "レニの個有技を表示します。", "Iron Claw", "View Lenny's personal skills."),
    19: ("パニッシュ", "ベロニカの個有技を表示します。", "Punishment", "View Veronica's personal skills."),
}


class TitleError(ValueError):
    pass


# ---------------------------------------------------------------------------- file structure

def _chain(b: bytes):
    o = 0
    while o + 16 <= len(b):
        ty, pc, _x, _y, stride, count, nxt = struct.unpack_from("<HBBHHII", b, o)
        yield o, ty, pc, stride, count
        if nxt == 0 or o + nxt > len(b):
            return
        o += nxt


def _attachment(b: bytes, path: Sequence[int]) -> Tuple[int, int]:
    """(offset, size) inside `b` of the attachment at `path` (one index per nested attachment table)."""
    base, size = 0, len(b)
    for idx in path:
        sub = b[base : base + size]
        tables = [(o, count) for o, ty, _pc, _st, count in _chain(sub) if ty == 12]
        if len(tables) != 1 or idx >= tables[0][1]:
            raise TitleError("no attachment %s" % (tuple(path),))
        off, _id, sz = struct.unpack_from("<III", sub, tables[0][0] + 16 + 12 * idx)
        if off + sz > size:
            raise TitleError("attachment %s runs past its parent" % (tuple(path),))
        base, size = base + off, sz
    return base, size


def _plate(b: bytes, path: Sequence[int]) -> Tuple[int, bytes]:
    off, size = _attachment(b, path)
    plate = bytes(b[off : off + size])
    w, h, bpp, _a, _b, _c, po, co = struct.unpack_from("<HHBBBBII", plate, 0)
    if bpp != 8 or h != TITLE_H or po != 16 or co != 16 + w * h or co + 1024 > len(plate):
        raise TitleError("attachment %s is not a heading plate" % (tuple(path),))
    return off, plate


def _csm1(words: Sequence[int]) -> List[int]:
    """The PS2 CSM1 palette order swaps entries 8-15 and 16-23 of every 32; doing it twice gives the original."""
    out = list(words)
    for base in range(0, 256, 32):
        out[base + 8 : base + 16], out[base + 16 : base + 24] = out[base + 16 : base + 24], out[base + 8 : base + 16]
    return out


def _pixels(plate: bytes) -> List[List[int]]:
    w, h = struct.unpack_from("<HH", plate, 0)
    clut = _csm1(struct.unpack_from("<256I", plate, 16 + w * h))
    return [[clut[plate[16 + y * w + x]] for x in range(w)] for y in range(h)]


def _alpha(c: int) -> int:
    return (c >> 24) & 255


def _lum(c: int) -> int:
    return ((c & 255) + ((c >> 8) & 255) + ((c >> 16) & 255)) // 3


# ---------------------------------------------------------------------------- letters

def _cores(img: List[List[int]]) -> List[List[Tuple[int, int]]]:
    """Bright letter cores, left to right. Anti-aliased edges and the outline are left out, so letters that touch
    in the plate come apart here."""
    h, w = len(img), len(img[0])
    bright = [[_lum(img[y][x]) > CORE_LUM and _alpha(img[y][x]) >= SOLID_ALPHA for x in range(w)] for y in range(h)]
    seen = [[False] * w for _ in range(h)]
    out: List[List[Tuple[int, int]]] = []
    for y in range(h):
        for x in range(w):
            if not bright[y][x] or seen[y][x]:
                continue
            seen[y][x] = True
            stack, px = [(y, x)], []
            while stack:
                cy, cx = stack.pop()
                px.append((cy, cx))
                for ny, nx in ((cy + 1, cx), (cy - 1, cx), (cy, cx + 1), (cy, cx - 1)):
                    if 0 <= ny < h and 0 <= nx < w and bright[ny][nx] and not seen[ny][nx]:
                        seen[ny][nx] = True
                        stack.append((ny, nx))
            if len(px) >= 3:
                out.append(px)
    out.sort(key=lambda px: min(x for _y, x in px))
    return out


def _letter(img: List[List[int]], cores: List[List[Tuple[int, int]]], pick: Sequence[int]) -> Dict[Tuple[int, int], int]:
    """The picked cores plus the edge pixels closer to them than to any other core."""
    own = {p for i in pick for p in cores[i]}
    other = {p for i, c in enumerate(cores) if i not in pick for p in c}

    def dist(y: int, x: int, s: set) -> int:
        best = 9
        for dy in range(-2, 3):
            for dx in range(-2, 3):
                if (y + dy, x + dx) in s:
                    best = min(best, max(abs(dy), abs(dx)))
        return best

    out: Dict[Tuple[int, int], int] = {}
    for y, row in enumerate(img):
        for x, c in enumerate(row):
            if _alpha(c) < SOLID_ALPHA or _lum(c) <= EDGE_LUM:
                continue
            d = dist(y, x, own)
            if d <= 2 and d <= dist(y, x, other):
                out[(y, x)] = c
    return out


def _glyph(img: List[List[int]]) -> set:
    return {(y, x) for y, row in enumerate(img) for x, c in enumerate(row) if _alpha(c) >= SOLID_ALPHA and _lum(c) > EDGE_LUM}


def _nearest(glyph: set, y: int, x: int) -> Optional[Tuple[int, int]]:
    best = None
    for dy in range(-HALO_REACH, HALO_REACH + 1):
        for dx in range(-HALO_REACH, HALO_REACH + 1):
            if (y - dy, x - dx) in glyph:
                d = dx * dx + dy * dy
                if best is None or d < best[0]:
                    best = (d, dx, dy)
    return (best[1], best[2]) if best else None


def _outline_model(images: Sequence[List[List[int]]]) -> Dict[Optional[Tuple[int, int]], Tuple[int, int, int, int]]:
    """Average color of the non-letter pixels by their offset from the nearest letter pixel."""
    sums: Dict[Optional[Tuple[int, int]], List[int]] = {}
    for img in images:
        glyph = _glyph(img)
        for y, row in enumerate(img):
            for x, c in enumerate(row):
                if (y, x) in glyph:
                    continue
                s = sums.setdefault(_nearest(glyph, y, x), [0, 0, 0, 0, 0])
                for k in range(4):
                    s[k] += (c >> (8 * k)) & 255
                s[4] += 1
    return {k: tuple(v[i] // v[4] for i in range(4)) for k, v in sums.items()}  # type: ignore[misc]


def compose(word: Sequence[object], sources: Dict[Tuple[str, Tuple[int, ...]], List[List[int]]],
            model: Dict[Optional[Tuple[int, int]], Tuple[int, int, int, int]]) -> List[List[int]]:
    cores = {k: _cores(img) for k, img in sources.items()}
    letters: Dict[Tuple[int, int], int] = {}
    cur = LEFT
    for item in word:
        if item == " ":
            cur += SPACE
            continue
        src, pick, nxt, kern = item  # type: ignore[misc]
        img, cs = sources[src], cores[src]
        if max(pick) >= len(cs) or (nxt is not None and nxt >= len(cs)):
            raise TitleError("a source plate does not split into the expected letters")
        px = _letter(img, cs, pick)
        left = min(x for (y, x) in px if y in X_ROWS)
        for (y, x), c in px.items():
            letters[(y, x - left + cur)] = c
        if nxt is None:
            cur += max(x for _y, x in px) - left + 2
        else:
            here = min(x for i in pick for (y, x) in cs[i] if y in X_ROWS)
            cur += min(x for (y, x) in cs[nxt] if y in X_ROWS) - here + kern
    if max(x for _y, x in letters) >= TITLE_W - HALO_REACH // 2:
        raise TitleError("the title does not fit its plate")
    glyph = set(letters)
    out = [[0] * TITLE_W for _ in range(TITLE_H)]
    for y in range(TITLE_H):
        for x in range(TITLE_W):
            if (y, x) in letters:
                out[y][x] = letters[(y, x)]
            else:
                r, g, b, a = model.get(_nearest(glyph, y, x), (0, 0, 0, 0))
                out[y][x] = r | (g << 8) | (b << 16) | (a << 24)
    return out


# ---------------------------------------------------------------------------- palette

def quantize(img: List[List[int]], colors: int = 256) -> Tuple[List[int], List[int]]:
    """(palette, indices): median cut over RGBA. Fully clear pixels share entry 0."""
    flat = [c if _alpha(c) else 0 for row in img for c in row]
    uniq = sorted(set(flat) - {0})
    if len(uniq) < colors:
        pal = [0] + uniq
    else:
        boxes = [uniq]
        while len(boxes) < colors - 1:
            best, axis, span = None, 0, -1
            for i, box in enumerate(boxes):
                if len(box) < 2:
                    continue
                for k in range(4):
                    ch = [(c >> (8 * k)) & 255 for c in box]
                    if max(ch) - min(ch) > span:
                        best, axis, span = i, k, max(ch) - min(ch)
            if best is None:
                break
            box = sorted(boxes.pop(best), key=lambda c: (c >> (8 * axis)) & 255)
            boxes += [box[: len(box) // 2], box[len(box) // 2 :]]
        pal = [0] + [sum(sum((c >> (8 * k)) & 255 for c in b) // len(b) << (8 * k) for k in range(4)) for b in boxes]
    pal += [0] * (colors - len(pal))
    cache: Dict[int, int] = {0: 0}

    def index(c: int) -> int:
        if c not in cache:
            cache[c] = min(range(1, colors), key=lambda i: sum(
                (((c >> (8 * k)) & 255) - ((pal[i] >> (8 * k)) & 255)) ** 2 for k in range(4)))
        return cache[c]

    return pal, [index(c) for c in flat]


def encode(plate: bytes, img: List[List[int]]) -> bytes:
    """`plate` with its pixels and palette replaced by `img` (same size)."""
    w, h = struct.unpack_from("<HH", plate, 0)
    pal, idx = quantize(img)
    out = bytearray(plate)
    out[16 : 16 + w * h] = bytes(idx)
    struct.pack_into("<256I", out, 16 + w * h, *_csm1(pal))
    return bytes(out)


# ---------------------------------------------------------------------------- the fix

def _page_list(b: bytearray) -> None:
    chunks = [(o, pc, st, n) for o, ty, pc, st, n in _chain(bytes(b)) if ty == PAGE_LIST_CHUNK]
    if len(chunks) != 1 or chunks[0][1] != 2:
        raise TitleError("PERSONAL.MSD has no page list")
    o, _pc, stride, count = chunks[0]
    first_attach = _attachment(bytes(b), (0,))[0]
    ptrs = {i: struct.unpack_from("<II", b, o + 16 + i * stride) for i in PAGES}
    lo = min(p for v in ptrs.values() for p in v)
    for i, (jp_name, jp_note, _n, _d) in PAGES.items():
        if i >= count:
            raise TitleError("the page list has no record %d" % i)
        for p, want in zip(ptrs[i], (jp_name, jp_note)):
            if bytes(b[p : b.index(b"\x00", p)]) != want.encode("cp932"):
                raise TitleError("page %d is not the US's Japanese" % i)
    if any(p >= lo for i in range(count) if i not in PAGES for p in struct.unpack_from("<II", b, o + 16 + i * stride)):
        raise TitleError("other pages share the string area")
    area = bytearray()
    for i, (_jn, _jd, name, note) in PAGES.items():
        for k, text in enumerate((name, note)):
            struct.pack_into("<I", b, o + 16 + i * stride + 4 * k, lo + len(area))
            area += text.encode("ascii") + b"\x00"
    if lo + len(area) > first_attach:
        raise TitleError("the English page names do not fit")
    b[lo:first_attach] = bytes(area) + bytes(first_attach - lo - len(area))


def build(files: Dict[str, bytes]) -> Tuple[Dict[str, bytes], List[str], List[str]]:
    """`files`: the US disc's SOURCE_FILES. Returns ({disc path: new file}, fixes applied, fixes skipped)."""
    done: List[str] = []
    skipped: List[str] = []
    personal = bytearray(files[PERSONAL])
    try:
        sources = {}
        for key, want in PLATE_SHA1.items():
            _off, plate = _plate(files[key[0]], key[1])
            if hashlib.sha1(plate).hexdigest() != want:
                raise TitleError("%s %s is not the US release's" % (key[0].split("/")[-1], key[1]))
            if key[0] == PERSONAL and key[1] in TARGETS:
                continue
            sources[key] = _pixels(plate)
        model = _outline_model(list(sources.values()))
        for path, title in TARGETS.items():
            off, plate = _plate(bytes(personal), path)
            if struct.unpack_from("<HH", plate, 0) != (TITLE_W, TITLE_H):
                raise TitleError("the %s plate is not %dx%d" % (title, TITLE_W, TITLE_H))
            personal[off : off + len(plate)] = encode(plate, compose(WORDS[title], sources, model))
        done.append("Iron Claw and Punishment page titles")
    except (TitleError, struct.error, KeyError, ValueError) as exc:
        personal = bytearray(files[PERSONAL])
        skipped.append("Iron Claw and Punishment page titles: %s" % exc)
    snap = bytes(personal)
    try:
        _page_list(personal)
        done.append("Iron Claw and Punishment page names")
    except (TitleError, struct.error, ValueError, UnicodeError) as exc:
        personal = bytearray(snap)
        skipped.append("Iron Claw and Punishment page names: %s" % exc)
    new = bytes(personal)
    return ({PERSONAL: new} if new != files[PERSONAL] else {}), done, skipped

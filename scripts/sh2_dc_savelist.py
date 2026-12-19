#!/usr/bin/env python3
# Written by NFG.
"""Save file names for the places the Director's Cut adds.

MENU/DAT/SAVELIST.MDT (measured on both discs of each version) is one chunk: {u16 type 47, u8 pointer count 1, u8, u16,
u16 stride 8, u32 count, u32 size 0}, then `count` records {u32 string offset, u32 save place id}, then the strings. Offsets
count from the start of the file. The US has 131 records, the DC 135: ids 87-90 (two in the Nahash Temple, two in the
Sea of Woods) are missing in the US, so a save made there shows an empty name. Neither
version's program seems to hold the count: the numbers 131 and 135 turn up in the same places in both.
"""
from __future__ import annotations

import struct
from typing import List, Tuple

PATH = "MENU/DAT/SAVELIST.MDT"
CHUNK_TYPE, STRIDE, HEADER = 47, 8, 16
SECTOR = 2048
# id -> name, in our own words but in the US list's "Place/Spot" style
NEW_NAMES = {
    87: "Nahash Temple/Entrance",
    88: "Nahash Temple/B3F",
    89: "Sea of Woods/Magimel Wagon",
    90: "Sea of Woods/Depths",
}


class SaveListError(ValueError):
    pass


def records(raw: bytes) -> List[Tuple[int, int]]:
    """(string offset, place id) for every record."""
    if len(raw) < HEADER:
        raise SaveListError("the save list is too short")
    kind, pointers, _, _, stride, count, _ = struct.unpack_from("<HBBHHII", raw, 0)
    if (kind, pointers, stride) != (CHUNK_TYPE, 1, STRIDE) or HEADER + STRIDE * count > len(raw):
        raise SaveListError("unexpected save list layout")
    recs = [struct.unpack_from("<II", raw, HEADER + STRIDE * i) for i in range(count)]
    if any(not HEADER + STRIDE * count <= at < len(raw) or raw.find(b"\x00", at) < 0 for at, _id in recs):
        raise SaveListError("a save name points outside the list")
    return recs


def names(raw: bytes) -> List[Tuple[int, bytes]]:
    return [(place, raw[at : raw.index(b"\x00", at)]) for at, place in records(raw)]


def add_save_names(us_raw: bytes, dc_raw: bytes) -> bytes:
    """The US list with the DC's extra places in English, at the DC's positions. A list that has them already comes back
    unchanged."""
    us, dc = records(us_raw), records(dc_raw)
    us_ids, dc_ids = [i for _a, i in us], [i for _a, i in dc]
    have = [i for i in us_ids if i in NEW_NAMES]
    if have:
        if us_ids == dc_ids and all(text == NEW_NAMES[i].encode("ascii") for i, text in names(us_raw) if i in NEW_NAMES):
            return us_raw
        raise SaveListError("the US list already has some of the Director's Cut places")
    if [i for i in dc_ids if i not in NEW_NAMES] != us_ids or sorted(i for i in dc_ids if i in NEW_NAMES) != sorted(NEW_NAMES):
        raise SaveListError("the two save lists do not match apart from the Director's Cut places")

    grow = STRIDE * len(NEW_NAMES)
    pool_at = HEADER + STRIDE * len(us)
    pool = bytearray(us_raw[pool_at:])
    old = iter(us)
    body = bytearray()
    for place in dc_ids:
        if place in NEW_NAMES:
            at = pool_at + grow + len(pool)
            pool += NEW_NAMES[place].encode("ascii") + b"\x00"
        else:
            at = next(old)[0] + grow
        body += struct.pack("<II", at, place)
    head = bytearray(us_raw[:HEADER])
    struct.pack_into("<I", head, 8, len(dc_ids))
    out = bytes(head + body + pool)
    out += bytes(-len(out) % 8)
    if (len(out) + SECTOR - 1) // SECTOR != (len(us_raw) + SECTOR - 1) // SECTOR:
        raise SaveListError("the longer list would need another disc sector")
    if [n for n in names(out) if n[0] not in NEW_NAMES] != names(us_raw) or [i for i, _t in names(out)] != dc_ids:
        raise SaveListError("the rebuilt save list does not read back")
    return out

#!/usr/bin/env python3
# Written by NFG.
"""World map location names the Director's Cut adds.

FIELD.BIN holds the world map's location table (14-byte entries: map name, x, y, flags). The US table already has the
DC's last entry, 45 = JU_01_U (the Sea of Woods), and the code handles 46 locations, but the US name list stops at 44.
Scripts open a location with `push id push 3 c27002`; the DC does that for 45 in KT_03_U (see sh2_dc_graft.SCENES).

WORLDMAP/WMAP0-4.DAT (measured on both discs of each version): u32 section count, u32 file size, then (tag[4], u32
offset) per section, sections 16-byte aligned and position independent. Section 11 ("msg") is the location names:
u32 string count, u16 start of strings 1..count-1, then the strings, two per location (name, then a reading that is
empty in the US). The DC's other changes to these files are its Japanese banner texture (section 8) and help text
(section 10), which the US has in English already.
"""
from __future__ import annotations

import struct
from typing import List

NAMES_SECTION = 11
US_LOCATIONS = 45
NEW_NAMES = ["Sea of Woods"]  # location 45, JU_01_U; DC 樹海


class WorldMapError(ValueError):
    pass


def _sections(raw: bytes) -> List[bytes]:
    n, size = struct.unpack_from("<II", raw, 0)
    if size != len(raw) or 8 + 8 * n > len(raw):
        raise WorldMapError("world map file size does not match its header")
    offs = [struct.unpack_from("<I", raw, 12 + 8 * i)[0] for i in range(n)] + [len(raw)]
    if any(b < a for a, b in zip(offs, offs[1:])):
        raise WorldMapError("world map sections are out of order")
    return [raw[offs[i] : offs[i + 1]] for i in range(n)]


def _strings(sec: bytes) -> List[bytes]:
    n = struct.unpack_from("<I", sec, 0)[0]
    base = 4 + 2 * (n - 1)
    starts = [0] + list(struct.unpack_from("<%dH" % (n - 1), sec, 4))
    out = []
    for s in starts:
        end = sec.find(b"\x00", base + s)
        if end < 0:
            raise WorldMapError("unterminated world map string")
        out.append(sec[base + s : end])
    return out


def _pack_strings(strings: List[bytes]) -> bytes:
    pool = bytearray()
    starts = []
    for s in strings:
        starts.append(len(pool))
        pool += s + b"\x00"
    if len(pool) > 0xFFFF:
        raise WorldMapError("world map names would pass 64 KiB")
    out = struct.pack("<I", len(strings)) + struct.pack("<%dH" % (len(strings) - 1), *starts[1:]) + bytes(pool)
    return out + bytes(-len(out) % 16)


def location_names(raw: bytes) -> List[bytes]:
    return _strings(_sections(raw)[NAMES_SECTION])[0::2]


def add_location_names(us_raw: bytes, dc_raw: bytes) -> bytes:
    """The US file with the DC's extra location names (in English) appended. A file that has them already comes back
    unchanged."""
    us_secs, dc_secs = _sections(us_raw), _sections(dc_raw)
    tags = [us_raw[8 + 8 * i : 12 + 8 * i] for i in range(len(us_secs))]
    if len(us_secs) != len(dc_secs) or len(us_secs) <= NAMES_SECTION or tags[NAMES_SECTION] != b"msg\x00":
        raise WorldMapError("unexpected world map layout")
    us_str, dc_str = _strings(us_secs[NAMES_SECTION]), _strings(dc_secs[NAMES_SECTION])
    want = US_LOCATIONS + len(NEW_NAMES)
    if len(dc_str) != 2 * want or not all(dc_str[2 * US_LOCATIONS :: 2]):
        raise WorldMapError("the DC lists %d strings, not %d" % (len(dc_str), 2 * want))
    if len(us_str) == 2 * want and [s for s in us_str[2 * US_LOCATIONS :: 2]] == [n.encode("ascii") for n in NEW_NAMES]:
        return us_raw
    if len(us_str) != 2 * US_LOCATIONS:
        raise WorldMapError("the US lists %d strings, not %d" % (len(us_str), 2 * US_LOCATIONS))
    for name in NEW_NAMES:
        us_str += [name.encode("ascii"), b""]
    secs = list(us_secs)
    secs[NAMES_SECTION] = _pack_strings(us_str)
    head = bytearray(us_raw[: struct.unpack_from("<I", us_raw, 12)[0]])
    body = bytearray()
    for i, s in enumerate(secs):
        body += bytes(-(len(head) + len(body)) % 16)
        struct.pack_into("<I", head, 12 + 8 * i, len(head) + len(body))
        body += s
    struct.pack_into("<I", head, 4, len(head) + len(body))
    out = bytes(head + body)
    if location_names(out) != location_names(us_raw) + [n.encode("ascii") for n in NEW_NAMES]:
        raise WorldMapError("rebuilt world map names do not read back")
    return out


def check_location_table(field_bin: bytes) -> None:
    """FIELD.BIN's location table has the DC's entry 45 (JU_01_U) right after 44 (IF_11_U)."""
    hits = []
    at = field_bin.find(b"JU_01_U\x00")
    while at >= 0:
        hits.append(at)
        at = field_bin.find(b"JU_01_U\x00", at + 1)
    if len(hits) != 1 or field_bin[hits[0] - 14 : hits[0] - 6] != b"IF_11_U\x00":
        raise WorldMapError("FIELD.BIN has no world map entry for JU_01_U after IF_11_U")

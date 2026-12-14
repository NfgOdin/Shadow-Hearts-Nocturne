#!/usr/bin/env python3
# Written by NFG.
"""Retime the English subtitles of Covenant's real-time cutscenes to the Japanese voice track (UnDub edition).

The UnDub build keeps the US `.LSD` container and swaps only its voice track (`PCMS`) for the Japanese one, so the
English lines in the `SBTD` track still carry the US timing. The Japanese track follows the Director's Cut timing,
which is the same in most lines but drifts by up to several seconds in some, and a few scenes split one line in two
or join two into one. This module lines the US lines up with the DC lines by their times and moves each English line
to where its Japanese line plays. No text is read or changed, only the start and end times.

Format (measured on the release files, 2026-12-13):
- `SBTD` packet payload: u16 line count at +0x00, u32 line table offset at +0x14.
- Each line is 0x20 bytes: text offsets for up to two rows, then float start and end in seconds at +0x14 and +0x18.
  Times are whole frames at 30 per second.
"""
from __future__ import annotations

import struct
from typing import List, Optional, Tuple

Times = List[Tuple[float, float]]

# Alignment costs, in seconds. A line left without a partner costs SKIP; a one to two or two to one match costs its
# start and end differences in full plus JOIN, so it only wins when the two short lines really tile the long one.
SKIP = 4.0
JOIN = 1.0
END_WEIGHT = 0.5  # a one to one match weighs its end difference at half: Japanese and English lines end differently
FPS = 30.0
LINE_SIZE = 0x20


def _sbtd_packet(lsd: bytes) -> Optional[Tuple[int, int]]:
    """(payload offset, payload length) of the first `SBTD` packet in an LSDH stream, or None."""
    if len(lsd) < 0x40 or lsd[:4] != b"LSDH":
        return None
    pos, idx, sbtd_idx = 0x40, 0, None
    while pos + 0x20 <= len(lsd):
        tag = lsd[pos : pos + 4]
        if not all(32 <= b < 127 for b in tag):
            break
        qw = struct.unpack_from("<H", lsd, pos + 0x10)[0]
        if qw == 0:
            break
        if tag == b"SBTD" and sbtd_idx is None:
            sbtd_idx = idx
        idx += 1
        pos += qw * 16
    if sbtd_idx is None:
        return None
    while pos + 16 <= len(lsd):
        tid, _frm, qsz, _fl = struct.unpack_from("<4I", lsd, pos)
        if tid == 0xFFFFFFFF:
            break
        if tid == sbtd_idx:
            if pos + 16 + qsz * 16 > len(lsd):
                return None
            return pos + 16, qsz * 16
        pos += 16 + qsz * 16
    return None


def _table(lsd: bytes) -> Optional[Tuple[int, int]]:
    """(absolute offset of the line table, line count), or None when the packet is missing or malformed."""
    pkt = _sbtd_packet(lsd)
    if pkt is None or pkt[1] < 0x18:
        return None
    base, size = pkt
    count = struct.unpack_from("<H", lsd, base)[0]
    off = struct.unpack_from("<I", lsd, base + 0x14)[0]
    if off < 0x18 or off + count * LINE_SIZE > size:
        return None
    return base + off, count


def read_times(lsd: bytes) -> Optional[Times]:
    """Start and end of every subtitle line in an `.LSD`, or None when it has no readable `SBTD` table."""
    tbl = _table(lsd)
    if tbl is None:
        return None
    at, count = tbl
    return [struct.unpack_from("<ff", lsd, at + LINE_SIZE * i + 0x14) for i in range(count)]


def align(us: Times, dc: Times) -> List[Tuple[str, int, int]]:
    """Line up US and DC lines in order. Returns steps `(op, us_index, dc_index)`:
    `m` one to one, `s` one US line over two DC lines, `g` two US lines over one DC line, `u` US line with no DC
    partner, `d` DC line with no English line."""
    n, m = len(us), len(dc)
    inf = float("inf")
    cost = [[inf] * (m + 1) for _ in range(n + 1)]
    back: List[List[Optional[Tuple[int, int, str]]]] = [[None] * (m + 1) for _ in range(n + 1)]
    cost[0][0] = 0.0
    for i in range(n + 1):
        for j in range(m + 1):
            c = cost[i][j]
            if c == inf:
                continue
            steps = []
            if i < n:
                steps.append((i + 1, j, SKIP, "u"))
            if j < m:
                steps.append((i, j + 1, SKIP, "d"))
            if i < n and j < m:
                steps.append((i + 1, j + 1, abs(us[i][0] - dc[j][0]) + END_WEIGHT * abs(us[i][1] - dc[j][1]), "m"))
            if i < n and j + 1 < m:
                steps.append((i + 1, j + 2, abs(us[i][0] - dc[j][0]) + abs(us[i][1] - dc[j + 1][1]) + JOIN, "s"))
            if i + 1 < n and j < m:
                steps.append((i + 2, j + 1, abs(us[i][0] - dc[j][0]) + abs(us[i + 1][1] - dc[j][1]) + JOIN, "g"))
            for ni, nj, add, op in steps:
                if c + add < cost[ni][nj]:
                    cost[ni][nj] = c + add
                    back[ni][nj] = (i, j, op)
    path: List[Tuple[str, int, int]] = []
    i, j = n, m
    while (i, j) != (0, 0):
        pi, pj, op = back[i][j]  # type: ignore[misc]
        path.append((op, pi, pj))
        i, j = pi, pj
    path.reverse()
    return path


def _frame(t: float) -> float:
    return round(t * FPS) / FPS


def retime(us: Times, dc: Times) -> Optional[Times]:
    """New times for the US lines that follow the DC lines, or None when the two tables do not line up well enough
    (fewer than half the US lines find a partner) and the US times should stay."""
    if not us or not dc:
        return None
    path = align(us, dc)
    new: List[Optional[Tuple[float, float]]] = [None] * len(us)
    for op, i, j in path:
        if op == "m":
            new[i] = (dc[j][0], dc[j][1])
        elif op == "s":
            new[i] = (dc[j][0], dc[j + 1][1])
        elif op == "g":
            # Share the DC line between the two English lines by their US lengths.
            s, e = dc[j]
            d0 = max(us[i][1] - us[i][0], 0.0)
            d1 = max(us[i + 1][1] - us[i + 1][0], 0.0)
            cut = _frame(s + (e - s) * (d0 / (d0 + d1) if d0 + d1 > 0 else 0.5))
            new[i] = (s, cut)
            new[i + 1] = (cut, e)
    anchored = [i for i, t in enumerate(new) if t is not None]
    if 2 * len(anchored) < len(us):
        return None
    # An English line with no Japanese partner moves by the shift of the nearest line before it (or after it).
    for i, t in enumerate(new):
        if t is not None:
            continue
        near = min(anchored, key=lambda a: (abs(a - i), a > i))
        shift = new[near][0] - us[near][0]  # type: ignore[index]
        new[i] = (_frame(us[i][0] + shift), _frame(us[i][1] + shift))
    # Keep the lines in order and end each one by the time the next one starts.
    starts: List[float] = []
    for t in new:
        starts.append(max(t[0], starts[-1] if starts else 0.0))  # type: ignore[index]
    out: Times = []
    for i, t in enumerate(new):
        e = t[1]  # type: ignore[index]
        if i + 1 < len(starts):
            e = min(e, starts[i + 1])
        out.append((starts[i], max(e, starts[i])))
    return out


def retime_lsd(target: bytes, dc_lsd: bytes) -> Tuple[bytes, str]:
    """Write DC-timed subtitle times into `target` (a US `.LSD`, usually after the voice swap).

    Returns `(bytes, status)` with status `'retimed'`, `'same'` (the times already match), `'weak'` (the tables do
    not line up, US times kept) or `'no_sbtd'`."""
    tbl = _table(target)
    us = read_times(target)
    dc = read_times(dc_lsd)
    if tbl is None or us is None or dc is None:
        return target, "no_sbtd"
    new = retime(us, dc)
    if new is None:
        return target, "weak"
    if all(abs(a[0] - b[0]) < 1e-6 and abs(a[1] - b[1]) < 1e-6 for a, b in zip(us, new)):
        return target, "same"
    out = bytearray(target)
    at = tbl[0]
    for i, (s, e) in enumerate(new):
        struct.pack_into("<ff", out, at + LINE_SIZE * i + 0x14, s, e)
    return bytes(out), "retimed"

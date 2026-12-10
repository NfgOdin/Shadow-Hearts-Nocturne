#!/usr/bin/env python3
# Written by NFG.
"""SPU-ADPCM decode, resample and encode for the voice track (PCMS) of Covenant's real-time cutscenes (.LSD).

Two Director's Cut cutscenes, LSD/N024.LSD and LSD/N104.LSD, carry their Japanese voices at 44,100 Hz where the US
files use 48,000 Hz, so the UnDub swap cannot copy them packet for packet. This module turns the Japanese track into a
48 kHz one with the same timing: decode both channels, resample with a 4-point cubic, encode again, and lay the blocks
out the way the US file has them.

Format (measured on the release files, 2026-12-09):
- PCMS track header: u16 channels at +0x24, u16 sample rate at +0x26, u32 bytes per channel at +0x28.
- PCMS packets hold 16-byte SPU-ADPCM blocks alternating left, right, left, right (one block each), every block with
  flag byte 0x02. Splitting at any other size gives left/right correlation near 0; one block gives about 0.5.
- Block decoding follows psx-spx ("SPU ADPCM Samples", and "CDROM XA-ADPCM" for the filter tables): shift is 12 minus
  the header's low nibble, filter is bits 4-6, five filters on the SPU.

Pure Python (the portable Python has no numpy), so the heavy steps run one process per channel.
"""
from __future__ import annotations

import struct
from array import array
from concurrent.futures import ProcessPoolExecutor
from typing import List, Optional, Sequence, Tuple

BLOCK = 16
SAMPLES_PER_BLOCK = 28
POS = (0, 60, 115, 98, 122)
NEG = (0, 0, -52, -55, -60)
FLAG = 0x02  # what every block in these tracks carries


def decode(adpcm: bytes) -> array:
    """SPU-ADPCM blocks to signed 16-bit samples (one channel)."""
    out = array("h", bytes(2 * SAMPLES_PER_BLOCK * (len(adpcm) // BLOCK)))
    o1 = o2 = 0
    k = 0
    for b in range(0, len(adpcm) - BLOCK + 1, BLOCK):
        h = adpcm[b]
        shift = 12 - (h & 0x0F)
        if shift < 0:
            shift = 0
        f = (h >> 4) & 7
        if f > 4:
            f = 0
        p, n = POS[f], NEG[f]
        for i in range(2, BLOCK):
            byte = adpcm[b + i]
            for t in (byte & 0x0F, byte >> 4):
                if t >= 8:
                    t -= 16
                s = (t << shift) + ((o1 * p + o2 * n + 32) >> 6)
                if s > 32767:
                    s = 32767
                elif s < -32768:
                    s = -32768
                out[k] = s
                k += 1
                o2 = o1
                o1 = s
    return out


def resample(src: Sequence[int], out_len: int) -> array:
    """Resample to `out_len` samples over the same duration with a 4-point cubic (Catmull-Rom)."""
    n = len(src)
    out = array("h", bytes(2 * out_len))
    if n == 0 or out_len == 0:
        return out
    step = n / out_len
    last = n - 1
    for k in range(out_len):
        x = k * step
        i = int(x)
        t = x - i
        y0 = src[i - 1] if i >= 1 else src[0]
        y1 = src[i] if i <= last else src[last]
        y2 = src[i + 1] if i + 1 <= last else src[last]
        y3 = src[i + 2] if i + 2 <= last else src[last]
        a = -0.5 * y0 + 1.5 * y1 - 1.5 * y2 + 0.5 * y3
        b = y0 - 2.5 * y1 + 2.0 * y2 - 0.5 * y3
        c = -0.5 * y0 + 0.5 * y2
        v = int(round(((a * t + b) * t + c) * t + y1))
        out[k] = 32767 if v > 32767 else (-32768 if v < -32768 else v)
    return out


def _quantize(pcm: Sequence[int], base: int, f: int, shift: int, o1: int, o2: int) -> Tuple[int, bytes, int, int]:
    """Encode one block with a fixed filter and shift against the decoder's real history. Returns (error, nibbles, o1, o2)."""
    p, n = POS[f], NEG[f]
    err = 0
    nib = []
    half = 1 << shift >> 1
    for j in range(SAMPLES_PER_BLOCK):
        x = pcm[base + j]
        pred = (o1 * p + o2 * n + 32) >> 6
        r = x - pred
        t = (r + half) >> shift if r >= 0 else -((-r + half) >> shift)
        if t > 7:
            t = 7
        elif t < -8:
            t = -8
        s = (t << shift) + pred
        if s > 32767:
            s = 32767
        elif s < -32768:
            s = -32768
        d = x - s
        err += d * d
        nib.append(t & 0x0F)
        o2 = o1
        o1 = s
    data = bytes(nib[i] | (nib[i + 1] << 4) for i in range(0, SAMPLES_PER_BLOCK, 2))
    return err, data, o1, o2


def encode(pcm: Sequence[int], flag: int = FLAG) -> bytes:
    """Signed 16-bit samples to SPU-ADPCM blocks (one channel), padded with silence to whole blocks."""
    blocks = (len(pcm) + SAMPLES_PER_BLOCK - 1) // SAMPLES_PER_BLOCK
    src = list(pcm) + [0] * (blocks * SAMPLES_PER_BLOCK - len(pcm))
    out = bytearray()
    o1 = o2 = 0
    for blk in range(blocks):
        base = blk * SAMPLES_PER_BLOCK
        # Rank the filters by how well they predict the input itself, then encode the two best for real.
        ranked = []
        for f in range(5):
            p, n = POS[f], NEG[f]
            h1, h2 = o1, o2
            peak = 0
            total = 0
            for j in range(SAMPLES_PER_BLOCK):
                x = src[base + j]
                r = x - ((h1 * p + h2 * n + 32) >> 6)
                a = r if r >= 0 else -r
                total += a
                if a > peak:
                    peak = a
                h2 = h1
                h1 = x
            ranked.append((total, f, peak))
        ranked.sort()
        best = None
        for _, f, peak in ranked[:2]:
            shift = 0
            while shift < 12 and (7 << shift) < peak:
                shift += 1
            for sh in {shift, max(0, shift - 1)}:
                cand = _quantize(src, base, f, sh, o1, o2)
                if best is None or cand[0] < best[0][0]:
                    best = (cand, f, sh)
        (err, data, n1, n2), f, sh = best
        out.append((f << 4) | (12 - sh))
        out.append(flag)
        out += data
        o1, o2 = n1, n2
    return bytes(out)


def split_channels(stream: bytes) -> Tuple[bytes, bytes]:
    """Alternating left/right 16-byte blocks to two channel streams."""
    left = b"".join(stream[i : i + BLOCK] for i in range(0, len(stream) - BLOCK + 1, 2 * BLOCK))
    right = b"".join(stream[i + BLOCK : i + 2 * BLOCK] for i in range(0, len(stream) - 2 * BLOCK + 1, 2 * BLOCK))
    return left, right


def join_channels(left: bytes, right: bytes) -> bytes:
    n = min(len(left), len(right))
    return b"".join(left[i : i + BLOCK] + right[i : i + BLOCK] for i in range(0, n - BLOCK + 1, BLOCK))


def convert_channel(job: Tuple[bytes, int]) -> bytes:
    """One channel: ADPCM to ADPCM with `out_samples` samples over the same duration."""
    adpcm, out_samples = job
    return encode(resample(decode(adpcm), out_samples))


def convert_stereo(stream: bytes, in_rate: int, out_rate: int, max_bytes_per_channel: int, workers: int = 2) -> bytes:
    """Convert an interleaved stereo stream from `in_rate` to `out_rate`, keeping its timing exactly (no stretch), and
    cut each channel to `max_bytes_per_channel` if it comes out longer. The caller pads any shortfall with silence."""
    left, right = split_channels(stream)
    in_samples = (len(left) // BLOCK) * SAMPLES_PER_BLOCK
    out_samples = (in_samples * out_rate + in_rate // 2) // in_rate  # the true rate; trimmed below, never squeezed
    jobs = [(left, out_samples), (right, out_samples)]
    results: Optional[List[bytes]] = None
    if workers > 1:
        try:
            with ProcessPoolExecutor(max_workers=2) as ex:
                results = list(ex.map(convert_channel, jobs))
        except Exception:  # no processes allowed here (frozen or embedded host): do it in this one
            results = None
    if results is None:
        results = [convert_channel(j) for j in jobs]
    return join_channels(results[0][:max_bytes_per_channel], results[1][:max_bytes_per_channel])


def pcms_header(track: bytes) -> Tuple[int, int, int]:
    """(channels, rate, bytes per channel) from a PCMS track header."""
    ch, rate, per_ch = struct.unpack_from("<HHI", track, 0x24)
    return ch, rate, per_ch

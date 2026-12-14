#!/usr/bin/env python3
"""Find Koudelka RAM flags by comparing save states.

Give it two groups of save states: "on" states, where the thing you are hunting is
happening (the save room "S" banner is up, a menu is open, a battle is running), and "off"
states, where it is not. It loads each state headless, dumps main RAM to a temp folder,
and prints the addresses that tell the two groups apart. The dumps are deleted afterward.

    python scripts/kdl_ram_diff.py --exe build/dev-d/nfg_psx.exe --game-dir games/koudelka \
        --on 0,2,4 --off 1,3,5

Tiers, best first:
  exact   every "on" state has the same value, every "off" state has the same value, and
          the two values differ. A plain flag looks like this.
  split   no "on" value appears in any "off" state, but values vary inside a group
          (a timer or fade counter that runs while the banner is up, for example).

--ram on:FILE / --ram off:FILE compare raw dumps you already have instead of running the
engine (this is what the tests use).
"""

from __future__ import annotations

import argparse
import shutil
import subprocess
import sys
import tempfile
from dataclasses import dataclass
from pathlib import Path

RAM_SIZE = 2 * 1024 * 1024
KSEG0 = 0x80000000


@dataclass
class Candidate:
    offset: int
    width: int
    tier: str
    on: list[int]
    off: list[int]


def _values(dump: bytes, offset: int, width: int) -> int:
    return int.from_bytes(dump[offset:offset + width], "little")


def diff_dumps(on: list[bytes], off: list[bytes], width: int = 1,
               start: int = 0, end: int = RAM_SIZE) -> list[Candidate]:
    """Return addresses that separate the on dumps from the off dumps, exact tier first."""
    if not on or not off:
        raise ValueError("need at least one on dump and one off dump")
    for d in on + off:
        if len(d) != RAM_SIZE:
            raise ValueError(f"RAM dump is {len(d)} bytes, expected {RAM_SIZE}")
    if width not in (1, 2, 4):
        raise ValueError("width must be 1, 2 or 4")

    exact: list[Candidate] = []
    split: list[Candidate] = []
    first = on[0]
    start -= start % width
    for off_ in range(start, end - width + 1, width):
        # Cheap reject first: most of RAM is identical across every state.
        chunk = first[off_:off_ + width]
        if all(d[off_:off_ + width] == chunk for d in off):
            continue
        on_v = [_values(d, off_, width) for d in on]
        off_v = [_values(d, off_, width) for d in off]
        on_set, off_set = set(on_v), set(off_v)
        if on_set & off_set:
            continue
        tier = "exact" if len(on_set) == 1 and len(off_set) == 1 else "split"
        (exact if tier == "exact" else split).append(Candidate(off_, width, tier, on_v, off_v))
    return exact + split


def _parse_slots(text: str) -> list[int]:
    out = []
    for part in text.split(","):
        part = part.strip()
        if not part:
            continue
        n = int(part)
        if not 0 <= n <= 9:
            raise argparse.ArgumentTypeError(f"slot {n} is outside 0-9")
        out.append(n)
    return out


def dump_slot(exe: Path, game_dir: Path, slot: int, frames: int, out: Path) -> bytes:
    cmd = [str(exe), "--game-dir", str(game_dir), "--headless", "--scale", "1",
           "--load-slot", str(slot), "--frames", str(frames), "--dump-ram", str(out)]
    res = subprocess.run(cmd, capture_output=True, text=True, timeout=300)
    if not out.exists():
        tail = (res.stderr or res.stdout or "").strip().splitlines()[-5:]
        raise RuntimeError(f"slot {slot}: no RAM dump (exit {res.returncode})\n  " + "\n  ".join(tail))
    return out.read_bytes()


def _fmt(vals: list[int], width: int) -> str:
    return ",".join(f"{v:0{width * 2}X}" for v in vals)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", type=Path, help="nfg_psx.exe (or psxrun.exe) to load the states with")
    ap.add_argument("--game-dir", type=Path, help="Koudelka game folder holding states/slot_N.state")
    ap.add_argument("--on", type=_parse_slots, default=[], help="slots where the thing is happening, e.g. 0,2,4")
    ap.add_argument("--off", type=_parse_slots, default=[], help="slots where it is not, e.g. 1,3,5")
    ap.add_argument("--ram", action="append", default=[], metavar="on|off:FILE",
                    help="use an existing raw 2 MB dump instead of a slot (repeatable)")
    ap.add_argument("--frames", type=int, default=1, help="frames to run after loading (default 1)")
    ap.add_argument("--width", type=int, default=1, choices=(1, 2, 4), help="compare bytes, halfwords or words")
    ap.add_argument("--start", type=lambda s: int(s, 0), default=0, help="first RAM offset to scan")
    ap.add_argument("--end", type=lambda s: int(s, 0), default=RAM_SIZE, help="end RAM offset (exclusive)")
    ap.add_argument("--limit", type=int, default=40, help="max candidates to print (default 40)")
    args = ap.parse_args(argv)

    on_dumps: list[bytes] = []
    off_dumps: list[bytes] = []
    for spec in args.ram:
        group, _, path = spec.partition(":")
        if group not in ("on", "off") or not path:
            ap.error(f"--ram wants on:FILE or off:FILE, got {spec!r}")
        (on_dumps if group == "on" else off_dumps).append(Path(path).read_bytes())

    if args.on or args.off:
        if not args.exe or not args.game_dir:
            ap.error("--on/--off need --exe and --game-dir")
        if set(args.on) & set(args.off):
            ap.error("a slot can't be both on and off")
        tmp = Path(tempfile.mkdtemp(prefix="kdl_ram_diff_"))
        try:
            for group, slots, dest in (("on", args.on, on_dumps), ("off", args.off, off_dumps)):
                for s in slots:
                    dest.append(dump_slot(args.exe, args.game_dir, s, args.frames, tmp / f"slot_{s}.ram"))
                    print(f"[dump] slot {s} ({group})", file=sys.stderr)
        finally:
            shutil.rmtree(tmp, ignore_errors=True)

    try:
        cands = diff_dumps(on_dumps, off_dumps, args.width, args.start, args.end)
    except ValueError as e:
        ap.error(str(e))

    n_exact = sum(1 for c in cands if c.tier == "exact")
    print(f"{len(on_dumps)} on, {len(off_dumps)} off, width {args.width}: "
          f"{n_exact} exact, {len(cands) - n_exact} split")
    for c in cands[:args.limit]:
        print(f"  {c.tier:5}  0x{KSEG0 + c.offset:08X}  on={_fmt(c.on, c.width)}  off={_fmt(c.off, c.width)}")
    if len(cands) > args.limit:
        print(f"  ... {len(cands) - args.limit} more (raise --limit or narrow --start/--end)")
    return 0


if __name__ == "__main__":
    sys.exit(main())

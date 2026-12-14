#!/usr/bin/env python3
"""Disc-free tests for scripts/kdl_ram_diff.py, using synthetic RAM dumps."""

import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts"))
import kdl_ram_diff as rd  # noqa: E402


def make(patch: dict[int, bytes]) -> bytes:
    ram = bytearray(rd.RAM_SIZE)
    for off, data in patch.items():
        ram[off:off + len(data)] = data
    return bytes(ram)


def test_exact_and_split() -> None:
    # 0x1000: plain flag (1 when on, 0 when off).  0x2000: fade timer, varies while on.
    # 0x3000: noise that differs per state but overlaps between groups, must be dropped.
    on = [make({0x1000: b"\x01", 0x2000: b"\x10", 0x3000: b"\x05"}),
          make({0x1000: b"\x01", 0x2000: b"\x20", 0x3000: b"\x07"})]
    off = [make({0x3000: b"\x07"}), make({0x3000: b"\x09"})]
    cands = rd.diff_dumps(on, off)
    got = [(c.offset, c.tier) for c in cands]
    assert got == [(0x1000, "exact"), (0x2000, "split")], got


def test_width_and_range() -> None:
    on = [make({0x4002: b"\x34\x12"})]
    off = [make({})]
    c = rd.diff_dumps(on, off, width=2)
    assert len(c) == 1 and c[0].offset == 0x4002 and c[0].on == [0x1234], c
    assert rd.diff_dumps(on, off, width=2, start=0x5000) == []


def test_rejects_bad_input() -> None:
    for args in (([], [make({})]), ([b"short"], [make({})])):
        try:
            rd.diff_dumps(*args)
        except ValueError:
            continue
        raise AssertionError("expected ValueError")


def test_cli_with_ram_files() -> None:
    with tempfile.TemporaryDirectory() as td:
        a, b = Path(td, "a.ram"), Path(td, "b.ram")
        a.write_bytes(make({0x10: b"\x01"}))
        b.write_bytes(make({}))
        assert rd.main(["--ram", f"on:{a}", "--ram", f"off:{b}"]) == 0


def main() -> int:
    tests = [v for k, v in globals().items() if k.startswith("test_") and callable(v)]
    for t in tests:
        t()
    print(f"[PASS] kdl_ram_diff_test ({len(tests)} tests)")
    return 0


if __name__ == "__main__":
    sys.exit(main())

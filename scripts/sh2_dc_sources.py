#!/usr/bin/env python3
# Written by NFG.
"""Known-good contents of the four discs the Covenant Director's Cut upgrade reads.

The list (`scripts/sh2_covenant_disc_hashes.py`, a Python file so releases ship it with the other scripts) holds, for each disc, the sha256 of its PKFINFO.TBL (which tells
the release and disc number apart) and a 64-bit sha256 prefix of every file in its PKB archives. Hashes only: nothing
from any disc is in it. `sh2_dc_upgrade.DiscReader` looks its disc up by the file table and then checks every file it
reads, so a bad dump or a different release is caught at the file it concerns, at no extra disc reads.

Make the list from the player's own discs:
    python scripts/sh2_dc_sources.py make scripts/sh2_covenant_disc_hashes.py <US disc 1> <US disc 2> <DC disc 1> <DC disc 2>
"""
from __future__ import annotations

import hashlib
import os
import sys
from typing import Dict, List, Optional, Tuple

DISCS: Tuple[Tuple[str, str], ...] = (
    ("us1", "Shadow Hearts: Covenant (USA) disc 1"),
    ("us2", "Shadow Hearts: Covenant (USA) disc 2"),
    ("dc1", "Shadow Hearts II Director's Cut (Japan) disc 1"),
    ("dc2", "Shadow Hearts II Director's Cut (Japan) disc 2"),
)
DISC_LABELS = dict(DISCS)


def short_hash(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()[:16]


class KnownDiscs:
    """The parsed hash list: `tables` maps a PKFINFO.TBL sha256 to a disc key, `files[key]` maps path to short hash."""

    def __init__(self, tables: Dict[str, str], files: Dict[str, Dict[str, str]]) -> None:
        self.tables = tables
        self.files = files

    def identify(self, pkf_raw: bytes) -> Optional[str]:
        return self.tables.get(hashlib.sha256(pkf_raw).hexdigest())


def parse(text: str) -> KnownDiscs:
    tables: Dict[str, str] = {}
    files: Dict[str, Dict[str, str]] = {k: {} for k, _ in DISCS}
    for raw in text.splitlines():
        if not raw or raw.startswith("#"):
            continue
        cols = raw.split("\t")
        if cols[0] == "TABLE" and len(cols) >= 3 and cols[1] in files:
            tables[cols[2]] = cols[1]
        elif cols[0] == "FILE" and len(cols) >= 4:
            for key in cols[3].split(","):
                if key in files:
                    files[key][cols[1]] = cols[2]
    return KnownDiscs(tables, files)


_loaded: Optional[KnownDiscs] = None


def load() -> Optional[KnownDiscs]:
    """The shipped list, or None when it is missing (a source checkout without it still upgrades, unchecked)."""
    global _loaded
    if _loaded is None:
        try:
            import sh2_covenant_disc_hashes as listed  # noqa: E402
        except ImportError:
            return None
        _loaded = parse(listed.LIST)
    return _loaded


def make(readers: List[Tuple[str, object]]) -> str:
    """Build the list from open `DiscReader`s, given as `(disc key, reader)`. Files with the same hash on several discs
    share one line."""
    by_file: Dict[Tuple[str, str], List[str]] = {}
    lines = [
        "# Known-good Covenant / Director's Cut disc contents for scripts/sh2_dc_sources.py. Hashes only, no disc data.",
        "# TABLE <disc> <sha256 of PKFINFO.TBL>; FILE <path> <first 16 hex of sha256> <discs holding that exact file>",
    ]
    for key, reader in readers:
        lines.append(f"TABLE\t{key}\t{hashlib.sha256(reader.pkf_raw).hexdigest()}")
        for path in sorted(reader.files):
            by_file.setdefault((path, short_hash(reader.read(path))), []).append(key)
        print(f"  hashed {DISC_LABELS[key]}: {len(reader.files)} files", file=sys.stderr)
    for (path, h), keys in sorted(by_file.items()):
        lines.append(f"FILE\t{path}\t{h}\t{','.join(keys)}")
    return "\n".join(lines) + "\n"


def main(argv: List[str]) -> int:
    if len(argv) != 6 or argv[0] != "make":
        print(__doc__)
        return 2
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import sh2_dc_upgrade as dc  # noqa: E402

    readers = [(key, dc.DiscReader(path, check_known=False)) for (key, _), path in zip(DISCS, argv[2:])]
    try:
        text = make(readers)
        with open(argv[1], "w", encoding="utf-8", newline="\n") as f:
            f.write("# Written by NFG.\n")
            f.write('"""Known-good Covenant and Director\'s Cut disc contents (hashes only, no disc data). Made by\n')
            f.write('`scripts/sh2_dc_sources.py make`; read by `sh2_dc_sources.load()`."""\n\n')
            f.write('LIST = """\\\n' + text + '"""\n')
    finally:
        for _, r in readers:
            r.close()
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

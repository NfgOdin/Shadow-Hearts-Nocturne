#!/usr/bin/env python3
# Written by NFG.
"""Verify 100% parity between CMakeLists.txt add_test() targets and .github/workflows/ci.yml.

Fails fast (<0.1s) before expensive Ninja builds if any unconditional CTest target in
CMakeLists.txt is missing from ci.yml's Ninja build command. Append `# ci-skip` to any
intentional local-only or hardware-specific add_test() line to opt it out.
"""

from __future__ import annotations

import pathlib
import re
import sys

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
if hasattr(sys.stderr, "reconfigure"):
    sys.stderr.reconfigure(encoding="utf-8", errors="replace")

_ADD_TEST_RE = re.compile(r"^\s*add_test\s*\(\s*NAME\s+([A-Za-z0-9_]+)")


def main() -> int:
    root = pathlib.Path(__file__).resolve().parent.parent
    cmake_path = root / "CMakeLists.txt"
    ci_path = root / ".github" / "workflows" / "ci.yml"

    cmake_lines = cmake_path.read_text(encoding="utf-8").splitlines()
    ci_text = ci_path.read_text(encoding="utf-8")

    targets: list[str] = []
    skipped: list[str] = []
    for line in cmake_lines:
        stripped = line.lstrip()
        if stripped.startswith("#"):
            continue
        m = _ADD_TEST_RE.match(line)
        if not m:
            continue
        name = m.group(1)
        if "ci-skip" in line.lower():
            skipped.append(name)
        elif name not in targets:
            targets.append(name)

    missing = [t for t in targets if not re.search(rf"\b{re.escape(t)}\b", ci_text)]
    if missing:
        print(f"[FAIL] Missing from .github/workflows/ci.yml Ninja build list: {', '.join(missing)}", file=sys.stderr)
        print("       Add each target to .github/workflows/ci.yml (or mark local-only tests with '# ci-skip').", file=sys.stderr)
        return 1

    skip_note = f" ({len(skipped)} opted out via # ci-skip)" if skipped else ""
    print(f"[OK] CI parity: {len(targets)} CTest targets verified in .github/workflows/ci.yml{skip_note}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

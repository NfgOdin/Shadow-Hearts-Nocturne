#!/usr/bin/env python3
# Written by NFG.
"""Validate all Shadow Hearts: Nocturne UI localization packs in assets/lang/*.json.

Checks:
  1. Valid UTF-8 JSON with `_meta` (`code`, `name`, `native_name`) and `strings` object.
  2. Placeholder parity (`{0}`, `{1}`, ...) against `en.json`.
  3. Reports missing or unknown keys compared to `en.json` (fails on broken placeholders or invalid JSON;
     pass `--strict` to also fail on missing keys).
"""
from __future__ import annotations

import argparse
import glob
import json
import os
import re
import sys

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
if hasattr(sys.stderr, "reconfigure"):
    sys.stderr.reconfigure(encoding="utf-8", errors="replace")

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LANG_DIR = os.path.join(ROOT, "assets", "lang")
PLACEHOLDER_RE = re.compile(r"\{(\d+)\}")


def load_pack(path: str) -> tuple[dict, dict[str, str]]:
    with open(path, "r", encoding="utf-8-sig") as f:
        data = json.load(f)
    if not isinstance(data, dict):
        raise ValueError("root must be a JSON object")
    meta = data.get("_meta")
    strings = data.get("strings")
    if not isinstance(meta, dict):
        raise ValueError("missing '_meta' object")
    for req in ("code", "name", "native_name"):
        if not isinstance(meta.get(req), str) or not meta[req].strip():
            raise ValueError(f"missing or empty '_meta.{req}'")
    if not isinstance(strings, dict):
        raise ValueError("missing 'strings' object")
    bad_vals = [k for k, v in strings.items() if not isinstance(k, str) or not isinstance(v, str)]
    if bad_vals:
        raise ValueError(f"non-string entries: {bad_vals[:5]}")
    return meta, strings


def main() -> int:
    ap = argparse.ArgumentParser(description="Validate assets/lang/*.json localization packs")
    ap.add_argument("--lang-dir", default=LANG_DIR)
    ap.add_argument("--strict", action="store_true", help="Fail if any pack is missing keys from en.json")
    args = ap.parse_args()

    en_path = os.path.join(args.lang_dir, "en.json")
    if not os.path.isfile(en_path):
        print(f"[ERROR] Missing reference pack: {en_path}", file=sys.stderr)
        return 1

    _, en_strings = load_pack(en_path)
    en_keys = set(en_strings.keys())
    errors = 0

    for path in sorted(glob.glob(os.path.join(args.lang_dir, "*.json"))):
        fname = os.path.basename(path)
        try:
            meta, strings = load_pack(path)
        except Exception as exc:
            print(f"[FAIL] {fname}: {exc}", file=sys.stderr)
            errors += 1
            continue

        keys = set(strings.keys())
        missing = sorted(en_keys - keys)
        extra = sorted(k for k in (keys - en_keys) if not k.startswith("ach."))

        ph_errors: list[str] = []
        for k in sorted(en_keys & keys):
            want = sorted(set(PLACEHOLDER_RE.findall(en_strings[k])))
            got = sorted(set(PLACEHOLDER_RE.findall(strings[k])))
            if want != got:
                ph_errors.append(f"{k}: expected {{{', '.join(want)}}}, got {{{', '.join(got)}}}")

        pct = (len(en_keys & keys) * 100.0 / len(en_keys)) if en_keys else 100.0
        status = "OK"
        if ph_errors or (args.strict and missing):
            status = "FAIL"
            errors += 1
        elif missing or extra:
            status = "WARN"

        print(f"[{status}] {fname:10s} ({meta['code']} / {meta['native_name']}): {len(strings)} keys, {pct:.0f}% of en.json")
        for err in ph_errors:
            print(f"       placeholder mismatch -> {err}", file=sys.stderr)
        if missing:
            print(f"       missing ({len(missing)}): {', '.join(missing[:10])}{'...' if len(missing) > 10 else ''}")
        if extra:
            print(f"       unknown ({len(extra)}): {', '.join(extra[:10])}{'...' if len(extra) > 10 else ''}")

    return 1 if errors else 0


if __name__ == "__main__":
    raise SystemExit(main())

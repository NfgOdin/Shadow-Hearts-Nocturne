#!/usr/bin/env python3
# Written by NFG.
"""Shadow Hearts: Covenant — Native Director's Cut Permanent Upgrader.

100% clean-room Nocturne-native upgrader that merges Japanese *Shadow Hearts II:
Director's Cut* (SLPS_732.14, Discs 1 & 2) content directly into an existing
unpacked US *Shadow Hearts: Covenant* virtual-disc installation
(`games/sh2-covenant/disc1_files` & `disc2_files`) WITHOUT copying or rewriting
the 4 GiB `.PKB` archives and WITHOUT requiring the original US ISOs again.

Key capabilities:
  - Smart folder scanner that auto-detects SLPS_732.14 Disc 1 (PVD '0') & Disc 2
    (PVD '1') in any ROMs folder (accepts raw .iso and .bin disc images).
  - Preserves pristine US baseline metadata (`.us_orig`) so re-running the
    upgrader (e.g., switching Regular <-> UnDub) is always clean and idempotent.
  - Appends new/upgraded assets into sector-aligned `unindexed/dc_shared.bin`
    (NTFS-hardlinked between Disc 1 & Disc 2) and `unindexed/dc_disc.bin`,
    rebuilds `PKFINFO.TBL` cleanly with hierarchical directory insertion, and
    atomically updates `disc_meta.bin` + `disc_manifest.tsv`.
  - Clean-room dynamic MIPS alignment patch for `FIELD.BIN` + `SHOP/TAILOR.DAT`
    enabling the Director's Cut 11th costume ("Beautiful Fool").
  - Imports all 155 Director's Cut-exclusive files (Nahash, Sea of Woods, Deeper
    Neam Ruins, Dog Shrine, Ring Soul quiz maps, BGM/SE banks, `PMOVIE.MSD`,
    and the `SH3_SP.LSD` preview movie), swaps in the DC opening movie
    (`OPENING/DEMO.LSD`), and upgrades Disc 2 `LSD/N125.LSD` ("The Promise") to
    the DC pre-rendered MPEG-2 movie with grafted US English `SBTD` subtitles.
  - Makes the Sea of Woods reachable: Shintaro's scene in KT_03_U opens world map
    location 45 (`sh2_dc_graft`), and the world map gets that location's name
    (`sh2_dc_worldmap`).
  - Names the save places only the DC has: Nahash Temple and Sea of Woods
    (`sh2_dc_savelist`).
  - Optional `--edition undub`: clean-room lossless UnDub swapping all 202
    Japanese battle voice banks (`BTLDATA/SOUND/SE/*.SSE`), 150 field story
    voice banks (`FIELD/SOUND/SE/*.SSE`), and 161 48 kHz cutscene `PCMS` tracks
    (`LSD/*.LSD`) while keeping 100% of US English subtitles & video.
  - Incrementally rebuilds `games/sh2-covenant/game.dll` (compiling only the
    updated `FIELD.BIN` overlay) and writes `games/sh2-covenant/dc_upgrade.json`.
"""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
import ctypes
import datetime
import difflib
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import time
from typing import Dict, List, Optional, Tuple

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.dirname(SCRIPT_DIR)
SECTOR = 2048
PKF_ALPHABET = ".0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ_"
DC_UPGRADE_VERSION = "2.0"

sys.path.insert(0, SCRIPT_DIR)
import nocturne_ui as ui  # noqa: E402
import sh2_dc_graft  # noqa: E402
import sh2_dc_menudata  # noqa: E402
import sh2_dc_msc  # noqa: E402
import sh2_dc_sources  # noqa: E402
import sh2_dc_subtitles  # noqa: E402
import sh2_dc_titles  # noqa: E402
import sh2_pcms  # noqa: E402
import sh2_dc_translate  # noqa: E402
import sh2_dc_savelist  # noqa: E402
import sh2_dc_worldmap  # noqa: E402
import sh2_prepare_overlays  # noqa: E402

FOOL_COSTUME_DESC = (
    "A bold ensemble that trades$practicality for sheer flair.$"
    "Only a true eccentric willing$to brave every stare can$wear this outfit."
)


# ---------------------------------------------------------------------------
# PKFINFO.TBL Base-40 Key Codec & Hierarchical Tree Rebuilder
# ---------------------------------------------------------------------------


def encode_pkf_key(name: str) -> bytes:
    digits = [PKF_ALPHABET.index(ch) + 1 for ch in name.upper() if ch in PKF_ALPHABET][:12]
    digits.extend([0] * (12 - len(digits)))
    hi, lo = [], []
    for g in range(3):
        val = (
            digits[g * 4]
            + digits[g * 4 + 1] * 40
            + digits[g * 4 + 2] * 1600
            + digits[g * 4 + 3] * 64000
        )
        hi.append(val >> 16)
        lo.append(val & 0xFFFF)
    return struct.pack(">4H", hi[0] + hi[1] * 40 + hi[2] * 1600, lo[0], lo[1], lo[2])


def decode_pkf_key(raw8: bytes) -> str:
    w0, l0, l1, l2 = struct.unpack(">4H", raw8)
    h2 = w0 // 1600
    rem = w0 % 1600
    h1 = rem // 40
    h0 = rem % 40
    chars: List[str] = []
    for hi, lo in ((h0, l0), (h1, l1), (h2, l2)):
        val = (hi << 16) | lo
        for _ in range(4):
            c = val % 40
            val //= 40
            if 1 <= c <= len(PKF_ALPHABET):
                chars.append(PKF_ALPHABET[c - 1])
    return "".join(chars)


class PkfNode:
    """One directory or file entry inside `PKFINFO.TBL`."""

    __slots__ = ("name", "key", "is_dir", "offset", "size", "children")

    def __init__(self, name: str, key: bytes, is_dir: bool, offset: int, size: int) -> None:
        self.name = name
        self.key = key
        self.is_dir = is_dir
        self.offset = offset
        self.size = size
        self.children: List[PkfNode] = []


class PkfTable:
    """Clean-room parser & hierarchical rebuilder for Shadow Hearts `PKFINFO.TBL`."""

    def __init__(self, raw: bytes) -> None:
        if len(raw) < 16:
            raise ValueError("PKFINFO.TBL too small")
        self.hdr_tail = raw[8:16]
        count = struct.unpack_from("<H", raw, 0)[0]
        if 16 + count * 16 > len(raw):
            raise ValueError(f"PKFINFO.TBL truncated: count={count}, bytes={len(raw)}")
        ents: List[Tuple[bytes, str, int, int]] = []
        for i in range(count):
            k = raw[16 + i * 16 : 24 + i * 16]
            off, sz = struct.unpack_from("<II", raw, 24 + i * 16)
            ents.append((k, decode_pkf_key(k), off, sz))
        self.root_nodes = self._build_nodes(ents, 0, count)

    def _build_nodes(
        self, ents: List[Tuple[bytes, str, int, int]], start: int, end: int
    ) -> List[PkfNode]:
        own_end = end
        nodes: List[PkfNode] = []
        subdir_refs: List[Tuple[PkfNode, int]] = []
        i = start
        while i < own_end:
            k, nm, off, sz = ents[i]
            if sz & 0x80000000:
                cs = start + ((sz & 0x7FFFFFFF) // 16)
                if cs < own_end:
                    own_end = cs
                node = PkfNode(nm, k, True, off, 0)
                nodes.append(node)
                subdir_refs.append((node, cs))
            else:
                nodes.append(PkfNode(nm, k, False, off, sz))
            i += 1
        subdir_refs.sort(key=lambda x: x[1])
        for idx, (node, cs) in enumerate(subdir_refs):
            next_cs = subdir_refs[idx + 1][1] if idx + 1 < len(subdir_refs) else end
            node.children = self._build_nodes(ents, cs, next_cs)
        return nodes

    def list_files(self) -> Dict[str, Tuple[Optional[str], int, int]]:
        """Return `{path: (root_pkb_or_None, abs_offset_in_16b_units, size_bytes)}`."""
        out: Dict[str, Tuple[Optional[str], int, int]] = {}

        def walk(nodes: List[PkfNode], prefix: str, root_pkb: Optional[str], base_off: int) -> None:
            for nd in nodes:
                path = f"{prefix}/{nd.name}" if prefix else nd.name
                if nd.is_dir:
                    rpkb = (nd.name + ".PKB") if not prefix else root_pkb
                    next_off = (base_off + nd.offset) if prefix else 0
                    walk(nd.children, path, rpkb, next_off)
                else:
                    out[path] = (root_pkb, base_off + nd.offset, nd.size)

        walk(self.root_nodes, "", None, 0)
        return out

    def find_node(self, path: str) -> Tuple[Optional[PkfNode], Optional[str], int]:
        """Return `(node, root_pkb, parent_base_off16)` for a file or directory path."""
        parts = [p.upper() for p in path.split("/") if p]
        cur_list = self.root_nodes
        root_pkb: Optional[str] = None
        base_off = 0
        for idx, comp in enumerate(parts):
            match = next((nd for nd in cur_list if nd.name.upper() == comp), None)
            if match is None:
                return None, root_pkb, base_off
            if idx == len(parts) - 1:
                return match, root_pkb, base_off
            if not match.is_dir:
                return None, root_pkb, base_off
            if idx == 0:
                root_pkb = match.name + ".PKB"
                base_off = 0
            else:
                base_off += match.offset
            cur_list = match.children
        return None, root_pkb, base_off

    def set_or_add_file(self, path: str, abs_off16: int, size: int) -> str:
        """Update an existing file or insert a new file into its parent directory.
        Returns root_pkb name (e.g. 'FIELD.PKB').
        """
        parts = [p.upper() for p in path.split("/") if p]
        if len(parts) < 2:
            raise ValueError(f"Expected PKB sub-path, got {path!r}")
        parent_path = "/".join(parts[:-1])
        fname = parts[-1]
        parent, root_pkb, parent_base = self.find_node(parent_path)
        if parent is None or not parent.is_dir:
            raise KeyError(f"Parent directory not found in PKFINFO.TBL: {parent_path!r}")
        if root_pkb is None:
            # Parent is a top-level PKB root directory (e.g. 'LSD', 'SHOP', 'OPENING')
            root_pkb = parent.name + ".PKB"
            dir_base = 0
        else:
            dir_base = parent_base + parent.offset
        rel_off16 = abs_off16 - dir_base
        if rel_off16 < 0 or rel_off16 > 0xFFFFFFFF:
            raise ValueError(f"Offset out of u32 range for {path}: abs={abs_off16}, dir_base={dir_base}")

        for ch in parent.children:
            if not ch.is_dir and ch.name.upper() == fname:
                ch.offset = rel_off16
                ch.size = size
                return root_pkb
        parent.children.append(PkfNode(fname, encode_pkf_key(fname), False, rel_off16, size))
        return root_pkb

    def serialize(self) -> bytes:
        """Flatten the tree into exact `PKFINFO.TBL` binary format (BFS/preorder directory slices)."""
        flat: List[List[object]] = []  # [key8, offset_u32, size_or_dir_u32]

        def emit_dir(nodes: List[PkfNode]) -> int:
            my_start = len(flat)
            dir_slots: List[Tuple[int, PkfNode]] = []
            for nd in nodes:
                idx = len(flat)
                flat.append([nd.key, nd.offset, 0 if nd.is_dir else nd.size])
                if nd.is_dir:
                    dir_slots.append((idx, nd))
            for idx, nd in dir_slots:
                child_start = emit_dir(nd.children)
                delta_bytes = (child_start - my_start) * 16
                flat[idx][2] = 0x80000000 | delta_bytes
            return my_start

        emit_dir(self.root_nodes)
        n = len(flat)
        hdr = struct.pack("<HHI", n, 16, n * 16) + self.hdr_tail
        body = b"".join(k + struct.pack("<II", off, sz) for k, off, sz in flat)
        return hdr + body


# ---------------------------------------------------------------------------
# Unified ISO9660 & Virtual Disc Folder Reader
# ---------------------------------------------------------------------------


def write_verified_pack(path: str, items: List[Tuple[str, bytes]]) -> Tuple[List[Tuple[str, int, int]], int, str]:
    """Write `items` back to back, each padded to a whole sector, then read the file back and check it.

    Returns `(layout, sectors, sha256_of_file)` where layout holds `(path, start_sector, byte_len)`.
    Every item is hashed as it is written and again from the file on disk after the atomic rename,
    so a short write or a bad disk is caught here instead of as a crash in game.
    """
    tmp = path + ".tmp"
    layout: List[Tuple[str, int, int]] = []
    want: List[bytes] = []
    cur = 0
    with open(tmp, "wb") as f:
        for name, data in items:
            layout.append((name, cur, len(data)))
            want.append(hashlib.sha256(data).digest())
            f.write(data)
            pad = (-len(data)) % SECTOR
            if pad:
                f.write(b"\x00" * pad)
            cur += (len(data) + SECTOR - 1) // SECTOR
    os.replace(tmp, path)
    if os.path.getsize(path) != cur * SECTOR:
        raise IOError(f"{os.path.basename(path)}: wrote {os.path.getsize(path)} bytes, expected {cur * SECTOR}")
    whole = hashlib.sha256()
    with open(path, "rb") as f:
        for (name, start, size), digest in zip(layout, want):
            f.seek(start * SECTOR)
            got = f.read(size)
            if len(got) != size or hashlib.sha256(got).digest() != digest:
                raise IOError(f"{os.path.basename(path)}: {name} did not read back the same as it was written")
        f.seek(0)
        for chunk in iter(lambda: f.read(1 << 20), b""):
            whole.update(chunk)
    return layout, cur, whole.hexdigest()


def write_verified_file(path: str, data: bytes) -> str:
    """Atomically write `data`, read it back, and return its sha256."""
    tmp = path + ".tmp"
    with open(tmp, "wb") as f:
        f.write(data)
    os.replace(tmp, path)
    digest = hashlib.sha256(data).hexdigest()
    with open(path, "rb") as f:
        if hashlib.sha256(f.read()).hexdigest() != digest:
            raise IOError(f"{os.path.basename(path)} did not read back the same as it was written")
    return digest


DC_HASH_LIST = "dc_hashes.json"


def write_dc_hash_list(dc_pack_root: str, fresh: Dict[str, Dict[str, object]]) -> None:
    """Merge `fresh` into `dc_pack/dc_hashes.json`, keeping entries for editions this run did not rebuild."""
    path = os.path.join(dc_pack_root, DC_HASH_LIST)
    listed: Dict[str, Dict[str, object]] = {}
    if os.path.isfile(path):
        try:
            with open(path, "r", encoding="utf-8") as f:
                listed = dict(json.load(f).get("files", {}))
        except (OSError, ValueError):
            listed = {}
    listed.update(fresh)
    listed = {k: v for k, v in listed.items() if os.path.isfile(os.path.join(dc_pack_root, k))}
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8", newline="\n") as f:
        json.dump({"algorithm": "sha256", "files": dict(sorted(listed.items()))}, f, indent=2)
        f.write("\n")
    os.replace(tmp, path)


def verify_dc_pack_hashes(dc_pack_root: str) -> List[str]:
    """Check every file listed in `dc_pack/dc_hashes.json`. Returns the names that are missing or changed."""
    with open(os.path.join(dc_pack_root, DC_HASH_LIST), "r", encoding="utf-8") as f:
        listed = json.load(f).get("files", {})
    bad: List[str] = []
    for rel, info in sorted(listed.items()):
        fp = os.path.join(dc_pack_root, rel)
        if not os.path.isfile(fp) or os.path.getsize(fp) != info.get("size"):
            bad.append(rel)
            continue
        h = hashlib.sha256()
        with open(fp, "rb") as f:
            for chunk in iter(lambda: f.read(1 << 20), b""):
                h.update(chunk)
        if h.hexdigest() != info.get("sha256"):
            bad.append(rel)
    return bad


def check_source_discs(readers: List[Tuple[str, Optional["DiscReader"]]]) -> None:
    """Say which known disc each source is. A Director's Cut source that is not the expected disc stops the upgrade; a US
    install that is not on the list only gets a warning (its files are still checked when they are on the list)."""
    if sh2_dc_sources.load() is None:
        print("  [Warning] No known-disc hash list found; source files are not checked.")
        return
    for want, reader in readers:
        if reader is None:
            continue
        label = sh2_dc_sources.DISC_LABELS[want]
        got = reader.known_disc
        if got == want:
            print(f"  [Check] {os.path.basename(reader.path)}: {label}, every file read is checked against its known hash.")
            continue
        found = f"it looks like {sh2_dc_sources.DISC_LABELS[got]}" if got else "its file table matches no known disc"
        if want.startswith("dc"):
            for r in readers:
                if r[1] is not None:
                    r[1].close()
            raise RuntimeError(
                f"{reader.path} is not {label}: {found}. Check the dump and that disc 1 and disc 2 are not swapped."
            )
        print(f"  [Warning] {reader.path}: expected {label}, but {found}. Continuing without file checks for it.")


class DiscReader:
    """Reads root files and PKFINFO-indexed files from an ISO or unpacked Nocturne folder."""

    def __init__(self, path: str, prefer_us_orig: bool = False, check_known: bool = True) -> None:
        self.path = os.path.abspath(path)
        self.known_disc: Optional[str] = None
        self._known_files: Dict[str, str] = {}
        self.is_folder = os.path.isdir(self.path)
        self.roots: Dict[str, Tuple[int, int, Optional[str]]] = {}
        self.total_sectors = 0
        self.meta_spans: List[Tuple[int, int, int]] = []
        self._fp = None

        if self.is_folder:
            manifest = os.path.join(self.path, "disc_manifest.tsv")
            orig_manifest = os.path.join(self.path, "disc_manifest.tsv.us_orig")
            use_manifest = orig_manifest if (prefer_us_orig and os.path.isfile(orig_manifest)) else manifest
            if not os.path.isfile(use_manifest):
                raise FileNotFoundError(f"disc_manifest.tsv not found in {self.path}")
            with open(use_manifest, "r", encoding="utf-8") as mf:
                for raw_line in mf:
                    line = raw_line.rstrip("\r\n")
                    if not line or line.startswith("#"):
                        continue
                    cols = line.split("\t")
                    if cols[0] == "TOTAL_SECTORS" and len(cols) >= 2:
                        self.total_sectors = int(cols[1])
                    elif cols[0] == "META" and len(cols) >= 4:
                        self.meta_spans.append((int(cols[1]), int(cols[2]), int(cols[3])))
                    elif cols[0] == "FILE" and len(cols) >= 6:
                        iso_rel = cols[4].replace("\\", "/").lstrip("/").upper()
                        self.roots[iso_rel] = (int(cols[2]), int(cols[3]), os.path.join(self.path, cols[5]))
            pkf_raw = self.read_root("PKFINFO.TBL")
        else:
            self._fp = open(self.path, "rb")
            self._fp.seek(0, 2)
            file_sz = self._fp.tell()
            self._raw_sector_size = SECTOR
            self._raw_data_offset = 0
            pvd = b""
            for sec_sz, data_off in ((2048, 0), (2352, 24), (2352, 16)):
                if file_sz >= 17 * sec_sz:
                    self._fp.seek(16 * sec_sz + data_off)
                    cand = self._fp.read(SECTOR)
                    if len(cand) == SECTOR and cand[1:6] == b"CD001":
                        self._raw_sector_size = sec_sz
                        self._raw_data_offset = data_off
                        pvd = cand
                        break
            if len(pvd) < SECTOR or pvd[1:6] != b"CD001":
                raise ValueError(f"Not a valid ISO9660 image: {self.path}")
            self.total_sectors = file_sz // self._raw_sector_size
            vol_sectors = struct.unpack_from("<I", pvd, 80)[0]
            if 0 < self.total_sectors < vol_sectors:
                print(
                    f"  [Warning] {os.path.basename(self.path)} is shorter than its disc says "
                    f"({self.total_sectors:,} of {vol_sectors:,} sectors). The dump may be cut off; "
                    "any file past the end will stop the upgrade."
                )
            root_lba = struct.unpack_from("<I", pvd, 158)[0]
            root_sz = struct.unpack_from("<I", pvd, 166)[0]
            raw_dir = self._read_iso_bytes(root_lba, 0, root_sz)
            pos = 0
            while pos < len(raw_dir):
                rec_len = raw_dir[pos]
                if rec_len == 0:
                    pos = ((pos // SECTOR) + 1) * SECTOR
                    continue
                flba = struct.unpack_from("<I", raw_dir, pos + 2)[0]
                fsz = struct.unpack_from("<I", raw_dir, pos + 10)[0]
                nlen = raw_dir[pos + 32]
                nm = raw_dir[pos + 33 : pos + 33 + nlen].decode("ascii", "replace").split(";", 1)[0].upper()
                self.roots[nm] = (flba, fsz, None)
                pos += rec_len
            pkf_raw = self.read_root("PKFINFO.TBL")

        self.pkf_raw = pkf_raw
        self.pkf = PkfTable(pkf_raw)
        self.files = self.pkf.list_files()
        known = sh2_dc_sources.load() if check_known else None
        if known is not None:
            self.known_disc = known.identify(pkf_raw)
            if self.known_disc:
                self._known_files = known.files.get(self.known_disc, {})

    def _check_known(self, path: str, data: bytes) -> bytes:
        want = self._known_files.get(path.upper())
        if want is not None and sh2_dc_sources.short_hash(data) != want:
            raise IOError(
                f"{path} on {os.path.basename(self.path)} is not the file the "
                f"{sh2_dc_sources.DISC_LABELS[self.known_disc]} has (bad dump or damaged copy). Re-dump the disc or "
                "rebuild the game from it, then run the upgrade again."
            )
        return data

    def _read_iso_bytes(self, start_lba: int, byte_off: int, sz: int) -> bytes:
        assert self._fp is not None
        if self._raw_sector_size == SECTOR and self._raw_data_offset == 0:
            self._fp.seek(start_lba * SECTOR + byte_off)
            return self._fp.read(sz)
        out = bytearray()
        cur_lba = start_lba + (byte_off // SECTOR)
        in_sec = byte_off % SECTOR
        rem = sz
        while rem > 0:
            self._fp.seek(cur_lba * self._raw_sector_size + self._raw_data_offset + in_sec)
            take = min(rem, SECTOR - in_sec)
            chunk = self._fp.read(take)
            if not chunk:
                break
            out.extend(chunk)
            rem -= len(chunk)
            cur_lba += 1
            in_sec = 0
        return bytes(out)

    def close(self) -> None:
        if self._fp is not None:
            self._fp.close()
            self._fp = None

    def __enter__(self) -> "DiscReader":
        return self

    def __exit__(self, *exc) -> None:
        self.close()

    def root_lba(self, name: str) -> int:
        return self.roots[name.upper()][0]

    def read_root(self, name: str, prefer_us_orig: bool = False) -> bytes:
        lba, sz, fp = self.roots[name.upper()]
        if self.is_folder:
            assert fp is not None
            if prefer_us_orig and os.path.isfile(fp + ".us_orig"):
                with open(fp + ".us_orig", "rb") as f:
                    return f.read()
            with open(fp, "rb") as f:
                return f.read()
        assert self._fp is not None
        data = self._read_iso_bytes(lba, 0, sz)
        if len(data) != sz:
            raise IOError(f"Short read for {name} from {self.path}: {len(data)} != {sz}")
        return data

    def read(self, path: str) -> bytes:
        rpkb, off16, sz = self.files[path.upper()]
        if rpkb is None:
            return self.read_root(path)
        lba, _, fp = self.roots[rpkb.upper()]
        byte_off = off16 * 16
        if self.is_folder:
            assert fp is not None
            with open(fp, "rb") as f:
                f.seek(byte_off)
                data = f.read(sz)
            if len(data) != sz:
                raise IOError(f"Short read for {path} from {fp}: {len(data)} != {sz}")
            return self._check_known(path, data)
        assert self._fp is not None
        data = self._read_iso_bytes(lba, byte_off, sz)
        if len(data) != sz:
            raise IOError(f"Short read for {path} from {self.path}: {len(data)} != {sz}")
        return self._check_known(path, data)


# ---------------------------------------------------------------------------
# Smart Folder Scanner for SLPS_732.14 (Director's Cut Discs 1 & 2)
# ---------------------------------------------------------------------------


def probe_dc_iso(path: str) -> Optional[int]:
    """Return 1 or 2 if `path` is Japanese Shadow Hearts II Director's Cut (SLPS_732.14), else None."""
    if not os.path.isfile(path):
        return None
    ext = os.path.splitext(path)[1].lower()
    if ext not in (".iso", ".bin"):
        return None
    try:
        import nocturne_setup as ns  # local import to avoid circularity at module import

        serial = ns.probe_ps2_iso_serial(path)
        if serial != "SLPS_732.14":
            return None
        marker = sh2_prepare_overlays.read_pvd_disc_marker(path)
        if marker == "0":
            return 1
        if marker == "1":
            return 2
        # Fallback if PVD marker stripped
        return 2 if sh2_prepare_overlays.is_disc2_filename(path) else 1
    except Exception:
        return None


def find_dc_isos_in_folder(folder: str, max_depth: int = 4) -> Dict[int, str]:
    """Scan `folder` recursively for JP Shadow Hearts II Director's Cut Disc 1 & Disc 2 ISOs."""
    found: Dict[int, str] = {}
    if not folder or not os.path.isdir(folder):
        return found
    root_depth = folder.rstrip("\\/").count(os.sep)
    for cur, dirs, files in os.walk(folder):
        depth = cur.rstrip("\\/").count(os.sep) - root_depth
        if depth >= max_depth:
            dirs[:] = []
        else:
            dirs[:] = [
                d
                for d in dirs
                if not d.startswith(".")
                and d.lower() not in ("$recycle.bin", "system volume information")
            ]
        for fn in sorted(files):
            if os.path.splitext(fn)[1].lower() not in (".iso", ".bin"):
                continue
            full = os.path.join(cur, fn)
            disc_num = probe_dc_iso(full)
            if disc_num in (1, 2) and disc_num not in found:
                found[disc_num] = full
                if len(found) == 2:
                    return found
    return found


# ---------------------------------------------------------------------------
# Clean-Room Binary Patchers: FIELD.BIN Tailor, TAILOR.DAT, SSE, LSDH
# ---------------------------------------------------------------------------


def _mask_mips_for_alignment(w: int) -> Tuple[int, int]:
    op = w >> 26
    if op in (2, 3):  # j / jal
        return (op, 0)
    if op in (0x01, 0x04, 0x05, 0x06, 0x07):  # branches
        return (op, (w >> 16) & 0x3FF)
    if op in (0x09, 0x0A, 0x0B, 0x0F, 0x20, 0x21, 0x23, 0x24, 0x25, 0x28, 0x29, 0x2B):
        return (op, (w >> 16) & 0x3FF)
    return (op, w & 0x03FFFFFF)


_TAILOR_OFFSET_OPS = (0x09, 0x20, 0x21, 0x23, 0x24, 0x25, 0x28, 0x29, 0x2B)


def _find_tailor_window(fb: bytes, win_bytes: int = 0x8800) -> Optional[Tuple[int, int]]:
    """Dynamically locate the ~34 KiB Tailor costume code window inside any MWo3 FIELD.BIN."""
    if len(fb) < 0x100:
        return None
    magic, _, base = struct.unpack_from("<3I", fb, 0)
    if magic != 0x336F574D:
        return None
    nwords = len(fb) // 4
    win_words = min(nwords, win_bytes // 4)
    if win_words < 64:
        return None

    # Prefix sums for the three unique Tailor code markers (O(N), ~5 ms for 600 KB FIELD.BIN)
    idx_p = [0] * (nwords + 1)
    loop_p = [0] * (nwords + 1)
    off_p = [0] * (nwords + 1)
    words = struct.unpack_from(f"<{nwords}I", fb, 0)
    ic = lc = oc = 0
    for i, w in enumerate(words):
        op = w >> 26
        imm = w & 0xFFFF
        if (w >> 16) == 0x2405 and 25 <= imm <= 31:
            ic += 1
        elif op in (0x0A, 0x0B) and imm in (10, 11):
            lc += 1
        elif op in _TAILOR_OFFSET_OPS and 0x14C <= imm <= 0x1B4 and ((w >> 21) & 31) != 29:
            oc += 1
        idx_p[i + 1] = ic
        loop_p[i + 1] = lc
        off_p[i + 1] = oc

    step = 256  # 1 KiB stride
    best_score = -1
    best_start = -1
    for s in range(0, nwords - win_words + 1, step):
        e = s + win_words
        di = idx_p[e] - idx_p[s]
        dl = loop_p[e] - loop_p[s]
        do = off_p[e] - off_p[s]
        if di >= 5 and dl >= 2 and do >= 100:
            score = di * 25 + dl * 40 + do
            if score > best_score:
                best_score = score
                best_start = s
    if best_start < 0:
        return None
    return (base + best_start * 4, base + (best_start + win_words) * 4)


def _align_tailor_windows(
    us_fb: bytes,
    dc_fb: bytes,
    ub: int,
    db: int,
    ua0: int,
    ua1: int,
    da0: int,
    da1: int,
) -> Tuple[bytes, Dict[str, int], Dict[str, int]]:
    uwords = [struct.unpack_from("<I", us_fb, a - ub)[0] for a in range(ua0, ua1, 4)]
    dwords = [struct.unpack_from("<I", dc_fb, a - db)[0] for a in range(da0, da1, 4)]
    sm = difflib.SequenceMatcher(
        None,
        [_mask_mips_for_alignment(w) for w in uwords],
        [_mask_mips_for_alignment(w) for w in dwords],
        autojunk=False,
    )

    out = bytearray(us_fb)
    stats = {"field_offset_plus4": 0, "tailor_index_plus1": 0, "dress_loop_10_to_11": 0}
    already = {"field_offset_dc": 0, "tailor_index_dc": 0, "dress_loop_11": 0}
    for tag, i1, i2, j1, j2 in sm.get_opcodes():
        if tag != "equal":
            continue
        for k in range(i2 - i1):
            uw = uwords[i1 + k]
            dw = dwords[j1 + k]
            op = uw >> 26
            uimm = uw & 0xFFFF
            rs = (uw >> 21) & 31
            if uw == dw:
                if op in _TAILOR_OFFSET_OPS and 0x150 <= uimm <= 0x1B4 and rs != 29:
                    already["field_offset_dc"] += 1
                elif (uw >> 16) == 0x2405 and 26 <= uimm <= 31:
                    already["tailor_index_dc"] += 1
                elif op in (0x0A, 0x0B) and uimm == 11:
                    already["dress_loop_11"] += 1
                continue
            if (uw & 0xFFFF0000) != (dw & 0xFFFF0000):
                continue
            addr = ua0 + (i1 + k) * 4
            dimm = dw & 0xFFFF
            if dimm == uimm + 4 and 0x14C <= uimm <= 0x1B0 and rs != 29:
                struct.pack_into("<I", out, addr - ub, dw)
                stats["field_offset_plus4"] += 1
            elif (uw >> 16) == 0x2405 and dimm == uimm + 1 and 25 <= uimm <= 30:
                struct.pack_into("<I", out, addr - ub, dw)
                stats["tailor_index_plus1"] += 1
            elif op in (0x0A, 0x0B) and uimm == 10 and dimm == 11:
                struct.pack_into("<I", out, addr - ub, dw)
                stats["dress_loop_10_to_11"] += 1
    return bytes(out), stats, already


def patch_field_bin_tailor(us_fb: bytes, dc_fb: bytes, base_serial: str = "") -> Tuple[bytes, Dict[str, int]]:
    """Clean-room MIPS alignment patcher porting the 11-costume Tailor support from DC FIELD.BIN."""
    magic_u, _, ub = struct.unpack_from("<3I", us_fb, 0)
    magic_d, _, db = struct.unpack_from("<3I", dc_fb, 0)
    if magic_u != 0x336F574D or magic_d != 0x336F574D:
        raise ValueError("Expected MWo3 header on US & DC FIELD.BIN")

    def _stats_ok(st: Dict[str, int]) -> bool:
        return st["field_offset_plus4"] >= 120 and st["tailor_index_plus1"] >= 5 and st["dress_loop_10_to_11"] == 2

    def _already_ok(al: Dict[str, int]) -> bool:
        return al["field_offset_dc"] >= 120 and al["tailor_index_dc"] >= 5 and al["dress_loop_11"] >= 2

    # 1. Fast path: exact known NTSC-U (SLUS_210.41) & JP DC (SLPS_732.14) Tailor windows. The window must reach
    #    0x53BC00: the dress code calls four helpers past 0x53B400 (US 0x53B670, 0x53B7A0, 0x53B950, 0x53BAE0) that
    #    use the same work area and TAILOR.DAT indices. Stopping at 0x53B400 left 6 field offsets and 4 indices in
    #    the US layout, which broke stepping back on the Change Dress page (issue #43).
    candidates: List[Tuple[Tuple[int, int], Tuple[int, int]]] = []
    ua0, ua1 = 0x533630, 0x53BC00
    da0, da1 = 0x5354E0, 0x53DC00
    if ua0 >= ub and ua1 - ub <= len(us_fb) and da0 >= db and da1 - db <= len(dc_fb):
        candidates.append(((ua0, ua1), (da0, da1)))

    # 2. Fallback: dynamic Tailor code-window locator (handles English/UnDub DC ISOs built on US FIELD.BIN
    #    where Tailor sits at 0x533630 instead of 0x5354E0, or alternate revisions with shifted offsets)
    dyn_u = _find_tailor_window(us_fb)
    dyn_d = _find_tailor_window(dc_fb)
    if dyn_u and dyn_d:
        pair = (dyn_u, dyn_d)
        if pair not in candidates:
            candidates.append(pair)

    if not candidates:
        raise ValueError("FIELD.BIN size smaller than expected Tailor code window")

    best_stats: Dict[str, int] = {"field_offset_plus4": 0, "tailor_index_plus1": 0, "dress_loop_10_to_11": 0}
    best_already: Dict[str, int] = {"field_offset_dc": 0, "tailor_index_dc": 0, "dress_loop_11": 0}
    for (cu0, cu1), (cd0, cd1) in candidates:
        patched, stats, already = _align_tailor_windows(us_fb, dc_fb, ub, db, cu0, cu1, cd0, cd1)
        if _stats_ok(stats):
            return patched, stats
        if _already_ok(already):
            # Already DC. Still take whatever is left (an install upgraded before the window reached 0x53BC00 has the
            # helpers in the US layout); on a fully patched file this changes nothing.
            stats["already_patched"] = 1
            return patched, stats
        if stats["field_offset_plus4"] >= best_stats["field_offset_plus4"]:
            best_stats = stats
            best_already = already

    serial_note = f" (installed base: {base_serial})" if base_serial else ""
    hint = (
        " Verify your Covenant base install is US NTSC-U (SLUS_210.41) and your Director's Cut ISO is "
        "unmodified Japanese Director's Cut (SLPS_732.14)."
    )
    raise RuntimeError(
        f"Unexpected Tailor alignment stats on FIELD.BIN{serial_note}: {best_stats} "
        f"(already_dc={best_already}, us_base=0x{ub:X} len={len(us_fb)}, dc_base=0x{db:X} len={len(dc_fb)}).{hint}"
    )


def patch_tailor_dat(us_td: bytes, dc_td: bytes) -> bytes:
    """Splice DC's 11th costume sketchbook model (entry 25) + English description into US SHOP/TAILOR.DAT."""

    def unpack_entries(blob: bytes) -> List[Tuple[bytes, bytes]]:
        cnt = struct.unpack_from("<I", blob, 0)[0]
        offs = [struct.unpack_from("<I", blob, 12 + 8 * i)[0] for i in range(cnt)] + [len(blob)]
        return [(blob[8 + 8 * i : 12 + 8 * i], blob[offs[i] : offs[i + 1]]) for i in range(cnt)]

    ue = unpack_entries(us_td)
    de = unpack_entries(dc_td)
    if len(ue) == 32 and ue[25][0] == b"mdl\x00":
        # Base install already has the 32-entry Director's Cut TAILOR.DAT (e.g., pre-patched DC ISO)
        merged = list(ue)
    elif len(ue) == 31 and len(de) == 32 and de[25][0] == b"mdl\x00":
        merged = ue[:25] + [de[25]] + ue[25:]
    else:
        raise ValueError(f"Unexpected TAILOR.DAT layout (US={len(ue)}, DC={len(de)})")
    # Append English description for dress 10 (slot 21 in the 22-entry Change Dress msg block)
    last_tag, last_msg = merged[-1]
    if last_tag == b"msg\x00":
        m = bytearray(last_msg)
        msg_cnt = struct.unpack_from("<H", m, 0)[0]
        if msg_cnt == 22:
            pool_base = 2 + 2 * msg_cnt
            off21 = struct.unpack_from("<H", m, 2 + 2 * 21)[0]
            if pool_base + off21 < len(m) and m[pool_base + off21] == 0:
                struct.pack_into("<H", m, 2 + 2 * 21, len(m) - pool_base)
                m += FOOL_COSTUME_DESC.encode("ascii") + b"\x00"
                merged[-1] = (last_tag, bytes(m))

    header_end = (8 + 8 * len(merged) + 0xF) & ~0xF
    body = bytearray()
    offsets: List[int] = []
    for _, payload in merged:
        offsets.append(header_end + len(body))
        body += payload
        body += bytes(-len(body) % 16)

    hdr = bytearray(header_end)
    struct.pack_into("<II", hdr, 0, len(merged), header_end + len(body))
    for i, (tag, _) in enumerate(merged):
        hdr[8 + 8 * i : 12 + 8 * i] = tag
        struct.pack_into("<I", hdr, 12 + 8 * i, offsets[i])
    return bytes(hdr) + bytes(body)


def patch_sse_voice_bank(us_sse: bytes, dc_sse: bytes) -> bytes:
    """Port a JP DC `.SSE` sound bank to US while preserving US SDRH wave-bank IDs."""
    if len(us_sse) < 48 or len(dc_sse) < 48:
        return dc_sse
    if us_sse[:4] != b"SDRH" or dc_sse[:4] != b"SDRH":
        return dc_sse
    out = bytearray(dc_sse)
    us_bank = struct.unpack_from("<I", us_sse, 0x0C)[0]
    if struct.unpack_from("<I", dc_sse, 0x0C)[0] != us_bank:
        struct.pack_into("<I", out, 0x0C, us_bank)
    # The wave-bank ID (high 16 bits at +0x28) is checked on its own: 009W08 has the same bank number at +0x0C in
    # both releases but a different wave-bank ID (US 0x9001, DC 0x9009). It keeps the US ID like the other three
    # renumbered banks (006W00, 006W09, 226M).
    us_wave = struct.unpack_from("<H", us_sse, 0x2A)[0]
    if struct.unpack_from("<H", dc_sse, 0x2A)[0] != us_wave:
        struct.pack_into("<H", out, 0x2A, us_wave)
    return bytes(out)


def _parse_lsd_tracks(blob: bytes) -> Tuple[List[Tuple[int, int, str, int, int]], int]:
    """Return `(tracks, stream_start)` where each track is `(idx, offset, tag, byte_len, flags)`."""
    if len(blob) < 0x40 or blob[:4] != b"LSDH":
        raise ValueError("Not an LSDH stream")
    pos = 0x40
    tracks: List[Tuple[int, int, str, int, int]] = []
    while pos + 16 <= len(blob):
        tag_b = blob[pos : pos + 4]
        if not all(32 <= b < 127 for b in tag_b):
            break
        qw, flags = struct.unpack_from("<HH", blob, pos + 0x10)
        if qw == 0:
            break
        tracks.append((len(tracks), pos, tag_b.decode("ascii"), qw * 16, flags))
        pos += qw * 16
    return tracks, pos


def swap_lsd_pcms_audio(us_lsd: bytes, dc_lsd: bytes, resample: bool = False, workers: int = 2) -> Tuple[bytes, str]:
    """Losslessly swap 48 kHz JP DC `PCMS` packets into a US `.LSD` cutscene container.

    Preserves 100% of US video, 3D animations, camera tracks, and English `SBTD` subtitles.
    With `resample`, a Japanese track at another rate (N024 and N104 are 44.1 kHz) is decoded, resampled to the US
    rate over the same length and encoded again (`sh2_pcms`), instead of being skipped.
    Returns `(patched_bytes, status)` where status is `'swapped'`, `'resampled'`, `'skipped_rate'`, or
    `'skipped_no_pcms'`.
    """
    utracks, ustart = _parse_lsd_tracks(us_lsd)
    dtracks, dstart = _parse_lsd_tracks(dc_lsd)
    u_pcms = next((t for t in utracks if t[2] == "PCMS"), None)
    d_pcms = next((t for t in dtracks if t[2] == "PCMS"), None)
    if u_pcms is None or d_pcms is None:
        return us_lsd, "skipped_no_pcms"

    u_ch_rate, u_per_ch = struct.unpack_from("<II", us_lsd, u_pcms[1] + 0x24)
    d_ch_rate, d_per_ch = struct.unpack_from("<II", dc_lsd, d_pcms[1] + 0x24)
    rate_differs = u_ch_rate != d_ch_rate
    if rate_differs and not (resample and (u_ch_rate & 0xFFFF) == 2 and (d_ch_rate & 0xFFFF) == 2):
        # e.g. N024 / N104 (44.1 kHz in DC vs 48 kHz in US): keep US audio cleanly
        return us_lsd, "skipped_rate"

    # Extract JP DC PCMS payload stream (each packet is interleaved L/R SPU-ADPCM chunks)
    d_tid = d_pcms[0]
    dc_chunks: List[bytes] = []
    pos = dstart
    while pos + 16 <= len(dc_lsd):
        tid, _frm, qsz, _fl = struct.unpack_from("<4I", dc_lsd, pos)
        if tid == 0xFFFFFFFF:
            break
        plen = qsz * 16
        if tid == d_tid:
            dc_chunks.append(dc_lsd[pos + 16 : pos + 16 + plen])
        pos += 16 + plen
    dc_stream = b"".join(dc_chunks)
    if rate_differs:
        # Each channel's bytes alternate block by block, so trim to the header's length before splitting.
        dc_stream = sh2_pcms.convert_stereo(
            dc_stream[: 2 * d_per_ch], d_ch_rate >> 16, u_ch_rate >> 16, u_per_ch, workers=workers
        )
        d_per_ch = u_per_ch  # the US slot keeps its length; anything past the Japanese audio is silence

    # Splice DC SPU-ADPCM bytes cleanly into US PCMS packet slots (exact same packet sizes & frame sync)
    out = bytearray(us_lsd)
    u_tid = u_pcms[0]
    pos = ustart
    cursor = 0
    dc_len = len(dc_stream)
    while pos + 16 <= len(out):
        tid, _frm, qsz, _fl = struct.unpack_from("<4I", out, pos)
        if tid == 0xFFFFFFFF:
            break
        plen = qsz * 16
        if tid == u_tid and plen > 0:
            take = min(plen, max(0, dc_len - cursor))
            if take > 0:
                out[pos + 16 : pos + 16 + take] = dc_stream[cursor : cursor + take]
                cursor += take
            if take < plen:
                # Pad remaining tail with silent valid 16-byte SPU-ADPCM blocks (all zeros)
                out[pos + 16 + take : pos + 16 + plen] = b"\x00" * (plen - take)
        pos += 16 + plen

    # Keep per-channel byte count clamped to US capacity so engine streaming buffer never over-reads
    struct.pack_into("<I", out, u_pcms[1] + 0x28, min(u_per_ch, d_per_ch))
    return bytes(out), ("resampled" if rate_differs else "swapped")


def graft_lsd_sbtd_subtitles(dc_lsd: bytes, us_lsd: bytes) -> bytes:
    """Graft US English `SBTD` subtitle pack into a DC pre-rendered `.LSD` (e.g. `N125.LSD`)."""
    utracks, ustart = _parse_lsd_tracks(us_lsd)
    dtracks, dstart = _parse_lsd_tracks(dc_lsd)
    u_sbtd = next((t for t in utracks if t[2] == "SBTD"), None)
    d_sbtd = next((t for t in dtracks if t[2] == "SBTD"), None)
    if u_sbtd is None or d_sbtd is None:
        return dc_lsd

    # Locate US SBTD packet payload
    us_payload: Optional[bytes] = None
    pos = ustart
    while pos + 16 <= len(us_lsd):
        tid, _frm, qsz, _fl = struct.unpack_from("<4I", us_lsd, pos)
        if tid == 0xFFFFFFFF:
            break
        plen = qsz * 16
        if tid == u_sbtd[0]:
            us_payload = us_lsd[pos + 16 : pos + 16 + plen]
            break
        pos += 16 + plen
    if us_payload is None:
        return dc_lsd

    us_qsz = (len(us_payload) + 15) // 16
    us_padded = us_payload + bytes(-len(us_payload) % 16)

    # Rebuild DC LSD with US SBTD packet swapped cleanly
    out = bytearray(dc_lsd[:dstart])
    # Update SBTD track header's payload qword count (+0x18)
    struct.pack_into("<I", out, d_sbtd[1] + 0x18, us_qsz)

    pos = dstart
    replaced = False
    while pos + 16 <= len(dc_lsd):
        tid, frm, qsz, fl = struct.unpack_from("<4I", dc_lsd, pos)
        if tid == 0xFFFFFFFF:
            out += dc_lsd[pos : pos + 16]
            pos += 16
            break
        plen = qsz * 16
        if tid == d_sbtd[0] and not replaced:
            out += struct.pack("<4I", tid, frm, us_qsz, fl) + us_padded
            replaced = True
        else:
            out += dc_lsd[pos : pos + 16 + plen]
        pos += 16 + plen
    if pos < len(dc_lsd):
        out += dc_lsd[pos:]
    return bytes(out)


# ---------------------------------------------------------------------------
# Virtual Disc Atomic Patcher (disc_meta.bin + disc_manifest.tsv + unindexed/)
# ---------------------------------------------------------------------------


def _patch_iso_dir_and_pvd(
    meta_bytes: bytes,
    meta_spans: List[Tuple[int, int, int]],
    old_tbl_lba: int,
    old_tbl_size: int,
    new_tbl_lba: int,
    new_tbl_size: int,
    new_total_sectors: int,
) -> bytes:
    """Update `PKFINFO.TBL` directory record and PVD Volume Space Size inside `disc_meta.bin`."""
    buf = bytearray(meta_bytes)

    # 1. Patch PVD sector 16 Volume Space Size (offset 80..88: LE + BE u32)
    for start_sec, count_sec, meta_off in meta_spans:
        if start_sec <= 16 < start_sec + count_sec:
            pvd_off = meta_off + (16 - start_sec) * SECTOR
            if pvd_off + SECTOR <= len(buf) and buf[pvd_off + 1 : pvd_off + 6] == b"CD001":
                struct.pack_into("<I", buf, pvd_off + 80, new_total_sectors)
                struct.pack_into(">I", buf, pvd_off + 84, new_total_sectors)
            break

    # 2. Patch ISO9660 directory record for PKFINFO.TBL
    needle = (
        struct.pack("<I", old_tbl_lba)
        + struct.pack(">I", old_tbl_lba)
        + struct.pack("<I", old_tbl_size)
        + struct.pack(">I", old_tbl_size)
    )
    repl = (
        struct.pack("<I", new_tbl_lba)
        + struct.pack(">I", new_tbl_lba)
        + struct.pack("<I", new_tbl_size)
        + struct.pack(">I", new_tbl_size)
    )
    patched = False
    search = 0
    while True:
        idx = buf.find(needle, search)
        if idx < 0:
            break
        rec = idx - 2
        if rec >= 0 and rec + 34 <= len(buf):
            nlen = buf[rec + 32]
            if rec + 33 + nlen <= len(buf):
                nm = buf[rec + 33 : rec + 33 + nlen].decode("latin1", errors="ignore").split(";", 1)[0].upper()
                if nm == "PKFINFO.TBL":
                    buf[idx : idx + 16] = repl
                    patched = True
        search = idx + 1

    if not patched:
        raise RuntimeError("Could not locate PKFINFO.TBL directory record in disc_meta.bin")
    return bytes(buf)


def ensure_us_baseline_backups(disc_dir: str) -> None:
    """Snapshot pristine US metadata files (used by legacy v1.1 tests/compat)."""
    for rel in ("disc_manifest.tsv", "disc_meta.bin", os.path.join("layer0", "FIELD.BIN")):
        src = os.path.join(disc_dir, rel)
        bak = src + ".us_orig"
        if os.path.isfile(src) and not os.path.isfile(bak):
            shutil.copy2(src, bak)


def restore_legacy_us_baseline_if_present(disc_dir: str) -> bool:
    """Restore pristine US virtual-disc files if a legacy v1.1 in-place upgrade left `.us_orig` backups."""
    restored = False
    for rel in ("disc_manifest.tsv", "disc_meta.bin", os.path.join("layer0", "FIELD.BIN")):
        src = os.path.join(disc_dir, rel)
        bak = src + ".us_orig"
        if os.path.isfile(bak):
            os.replace(bak, src)
            restored = True
    for old_unidx in ("dc_shared.bin", "dc_disc.bin", "dc_pkfinfo.tbl"):
        p = os.path.join(disc_dir, "unindexed", old_unidx)
        if os.path.isfile(p):
            try:
                os.remove(p)
            except OSError:
                pass
    return restored


def _hardlink_or_copy(src: str, dst: str) -> None:
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    tmp = dst + ".tmp"
    if os.path.exists(tmp):
        os.remove(tmp)
    try:
        os.link(src, tmp)
        os.replace(tmp, dst)
    except OSError:
        if os.path.exists(tmp):
            os.remove(tmp)
        shutil.copy2(src, tmp)
        os.replace(tmp, dst)


def detect_installed_covenant_serial(disc_dir: str) -> str:
    """Read BOOT2 serial (e.g. SLUS_210.41, SLES_820.30, SLPS_732.14) from unpacked disc1_files/layer0/SYSTEM.CNF."""
    for rel in (os.path.join("layer0", "SYSTEM.CNF"), "SYSTEM.CNF"):
        cnf = os.path.join(disc_dir, rel)
        if os.path.isfile(cnf):
            try:
                text = open(cnf, "rb").read(4096).decode("latin1", errors="ignore").upper()
                m = re.search(r"([A-Z]{4}_\d{3}\.\d{2})", text)
                if m:
                    return m.group(1)
            except OSError:
                pass
    return ""


def apply_dc_upgrade_to_virtual_discs(
    game_dir: str,
    dc1_iso: str,
    dc2_iso: Optional[str],
    edition: str,
    workers: int = 0,
    allow_online_translate: bool = True,
    active_edition: Optional[str] = None,
) -> Dict[str, object]:
    """Perform the clean-room, non-destructive Director's Cut upgrade into `dc_pack/`."""
    t0 = time.monotonic()
    d1_dir = os.path.join(game_dir, "disc1_files")
    d2_dir = os.path.join(game_dir, "disc2_files")
    has_d2 = bool(dc2_iso and os.path.isdir(d2_dir) and os.path.isfile(os.path.join(d2_dir, "disc_manifest.tsv")))
    if not os.path.isfile(os.path.join(d1_dir, "disc_manifest.tsv")):
        raise RuntimeError(f"Unpacked US Disc 1 not found in {d1_dir}. Build Covenant first!")

    if edition not in ("regular", "undub", "both"):
        raise ValueError(f"Unsupported Director's Cut edition: {edition!r}")
    editions_to_build = ["regular", "undub"] if edition == "both" else [edition]
    resolved_active = active_edition if active_edition in ("regular", "undub") else (
        "regular" if edition == "both" else edition
    )

    if restore_legacy_us_baseline_if_present(d1_dir):
        print("  [Safe] Restored pristine US Disc 1 baseline from legacy v1.1 .us_orig backups.")
    if has_d2 and restore_legacy_us_baseline_if_present(d2_dir):
        print("  [Safe] Restored pristine US Disc 2 baseline from legacy v1.1 .us_orig backups.")

    base_serial = detect_installed_covenant_serial(d1_dir)
    if base_serial.startswith("SLES_"):
        raise RuntimeError(
            f"Installed Covenant base is PAL ({base_serial}). The Director's Cut upgrader currently requires a "
            "US NTSC-U (SLUS_210.41 / SLUS_210.44) Covenant base install. Rebuild Covenant using your US Disc 1 & 2 "
            "ISOs first (your memcard.ps2 saves will be preserved), then re-run this upgrader."
        )
    if base_serial in ("SLPS_732.14", "SLPS_732.15", "SLPM_732.14", "SLPM_732.15", "SLPM_658.88"):
        raise RuntimeError(
            f"Installed Covenant base is already Japanese Director's Cut ({base_serial})! "
            "It includes all Director's Cut content natively and does not need the US upgrader."
        )
    if base_serial.startswith("SLPS_") or base_serial.startswith("SLPM_"):
        raise RuntimeError(
            f"Installed Covenant base is Japanese Original ({base_serial}). The Director's Cut upgrader is for "
            "US NTSC-U (SLUS_210.41) Covenant installs; Japanese players can install their JP Director's Cut "
            "(SLPS_732.14) ISOs directly via Setup."
        )

    # Auto-backup existing memcard.ps2 before touching any files so mid-playthrough saves are always safe
    mc_path = os.path.join(game_dir, "memcard.ps2")
    if os.path.isfile(mc_path):
        backups_dir = os.path.join(game_dir, "backups")
        os.makedirs(backups_dir, exist_ok=True)
        stamp = time.strftime("%Y%m%d_%H%M%S")
        mc_bak = os.path.join(backups_dir, f"memcard_pre_dc_{stamp}.ps2")
        shutil.copy2(mc_path, mc_bak)
        print(f"  [Safe] Backed up existing memcard.ps2 -> backups/{os.path.basename(mc_bak)}")

    print(f"  [1/5] Opening US baseline virtual discs & JP Director's Cut ISOs ({edition})...")
    us1 = DiscReader(d1_dir, prefer_us_orig=False)
    dc1 = DiscReader(dc1_iso, prefer_us_orig=False)
    us2 = DiscReader(d2_dir, prefer_us_orig=False) if has_d2 else None
    dc2 = DiscReader(dc2_iso, prefer_us_orig=False) if (has_d2 and dc2_iso) else None
    check_source_discs([("us1", us1), ("dc1", dc1), ("us2", us2), ("dc2", dc2)])

    try:
        # 1. Patch FIELD.BIN (Tailor 11th costume) cleanly via MIPS instruction alignment
        print("  [2/5] Patching FIELD.BIN (Tailor 11th costume) & SHOP/TAILOR.DAT into dc_pack/...")
        us_fb = us1.read_root("FIELD.BIN")
        dc_fb = dc1.read_root("FIELD.BIN")
        patched_fb, tailor_stats = patch_field_bin_tailor(us_fb, dc_fb, base_serial=base_serial)
        patched_tailor = patch_tailor_dat(us1.read("SHOP/TAILOR.DAT"), dc1.read("SHOP/TAILOR.DAT"))
        if tailor_stats.get("already_patched"):
            fixed = tailor_stats["field_offset_plus4"] + tailor_stats["tailor_index_plus1"] + tailor_stats["dress_loop_10_to_11"]
            if fixed:
                print(f"        FIELD.BIN already had Director's Cut Tailor support; finished {fixed} Change Dress spots it was missing.")
            else:
                print("        FIELD.BIN already contains 11-costume Director's Cut Tailor support (preserved).")
        else:
            print(
                f"        FIELD.BIN Tailor patches: +{tailor_stats['field_offset_plus4']} struct offsets, "
                f"+{tailor_stats['tailor_index_plus1']} TAILOR.DAT indices, "
                f"+{tailor_stats['dress_loop_10_to_11']} loop bounds (10 -> 11)"
            )

        dc_pack_root = os.path.join(game_dir, "dc_pack")
        os.makedirs(dc_pack_root, exist_ok=True)
        dc_field_dst = os.path.join(dc_pack_root, "FIELD_dc.bin")
        field_sha = write_verified_file(dc_field_dst, patched_fb)

        # 2. Collect SHARED base assets (identical across Regular and UnDub)
        print("  [3/5] Building non-destructive Director's Cut pack (dc_pack/) + English .MSC localization...")
        base_shared_items: List[Tuple[str, bytes]] = []
        dc1_only = sorted(set(dc1.files) - set(us1.files))
        shared_dc_only = [p for p in dc1_only if p != "LSD/SH3_SP.LSD"]

        raw_dc_mscs: Dict[str, bytes] = {}
        all_sjis: List[bytes] = []
        for p in shared_dc_only:
            if p.startswith("FIELD/MPS/") and p.endswith(".MSC"):
                blob = dc1.read(p)
                raw_dc_mscs[p] = blob
                try:
                    all_sjis.extend(sh2_dc_msc.collect_sjis_strings(blob))
                except Exception:
                    pass

        # Director's Cut scenes on maps both versions share: find the Japanese lines they need first, so they are
        # translated together with the rest.
        scene_sources: Dict[str, Tuple[bytes, bytes]] = {}
        for scene, maps in sh2_dc_graft.SCENES.items():
            for path, steps in maps.items():
                if path in scene_sources or path not in dc1.files or path not in us1.files:
                    continue
                scene_sources[path] = (dc1.read(path), us1.read(path))
                try:
                    all_sjis.extend(sh2_dc_graft.lines_needed(*scene_sources[path], steps))
                except Exception:
                    pass  # reported when the scene is built below

        # Menu and data fixes (Library, Profile, Help, attack and skill names, unnamed items, the Beautiful Fool costume):
        # their Japanese lines too.
        menu_sources: Optional[sh2_dc_menudata.Sources] = None
        try:
            menu_sources = sh2_dc_menudata.Sources(
                us1.read("MENU/DAT/CMDMENU.MSD"), dc1.read("MENU/DAT/CMDMENU.MSD"),
                us1.read("COMMON/SSHMES.NA"), us1.read("COMMON/SSHDAT.NA"),
                dc1.read("COMMON/SSHMES.JPN"), dc1.read("COMMON/SSHDAT.JPN"),
            )
            all_sjis.extend(sh2_dc_menudata.lines_needed(menu_sources))
        except Exception as exc:
            print(f"        [Warning] Skipped the menu and data fixes: {exc}")
            menu_sources = None

        cache_path = os.path.join(game_dir, "dc_en_cache.json")
        tr_map = sh2_dc_translate.build_translation_map(
            all_sjis,
            cache_path=cache_path,
            allow_online=allow_online_translate,
        )

        dc_msc_localized_files = 0
        dc_msc_localized_strings = 0
        for p in shared_dc_only:
            if p in raw_dc_mscs:
                raw_item = raw_dc_mscs[p]
                if p == sh2_dc_msc.KS00_PATH:
                    try:
                        raw_item = sh2_dc_msc.ks00_opening_caption(raw_item)
                    except Exception as exc:
                        print(f"        [Warning] Left the Nahash opening caption as it was: {exc}")
                try:
                    raw_item, nloc = sh2_dc_msc.sanitize_dc_msc_for_us_font(raw_item, translations=tr_map)
                    if nloc > 0:
                        dc_msc_localized_files += 1
                        dc_msc_localized_strings += nloc
                except Exception as exc:
                    print(f"        [warn] Kept raw {p} ({exc})")
            else:
                raw_item = dc1.read(p)
            base_shared_items.append((p, raw_item))

        dc_scenes_added: List[str] = []
        for scene, maps in sh2_dc_graft.SCENES.items():
            built: List[Tuple[str, bytes]] = []
            try:
                for path, steps in maps.items():
                    if path not in scene_sources:
                        raise sh2_dc_graft.GraftError(f"{path} is missing on one of the discs")
                    raw, _log = sh2_dc_graft.graft_map(
                        *scene_sources[path], steps, lambda jp: sh2_dc_msc.localize_line(jp, tr_map)
                    )
                    built.append((path, raw))
            except Exception as exc:  # a scene is all or nothing: its maps hand over to each other
                print(f"        [Warning] Skipped the Director's Cut scene {scene!r}: {exc}")
                continue
            base_shared_items.extend(built)
            dc_scenes_added.append(scene)
        print(f"        Director's Cut scenes on shared maps: {len(dc_scenes_added)} of {len(sh2_dc_graft.SCENES)} "
              f"({', '.join(dc_scenes_added) or 'none'})")

        dc_menu_fixes: List[str] = []
        if menu_sources is not None:
            try:
                menu_files, dc_menu_fixes, menu_skipped = sh2_dc_menudata.build(
                    menu_sources,
                    lambda jp: sh2_dc_msc.localize_line(jp, tr_map).decode("ascii", errors="ignore").replace("$", " "),
                )
                base_shared_items.extend(menu_files.items())
                for why in menu_skipped:
                    print(f"        [Warning] Skipped a menu fix: {why}")
            except Exception as exc:
                print(f"        [Warning] Skipped the menu and data fixes: {exc}")
                dc_menu_fixes = []
        # Personal screen headings and page names for Lenny's and Veronica's skill pages (PERSONAL.MSD).
        try:
            title_files, title_fixes, title_skipped = sh2_dc_titles.build(
                {p: us1.read(p) for p in sh2_dc_titles.SOURCE_FILES})
            base_shared_items.extend(title_files.items())
            dc_menu_fixes = dc_menu_fixes + title_fixes
            for why in title_skipped:
                print(f"        [Warning] Skipped a menu fix: {why}")
        except Exception as exc:
            print(f"        [Warning] Skipped the Personal screen titles: {exc}")
        print(f"        Menu and data fixes: {len(dc_menu_fixes)} ({', '.join(dc_menu_fixes) or 'none'})")

        msc_hooks_applied: List[str] = []
        for path, fn in (
            ("FIELD/MPS/CA_02_U.MSC", sh2_dc_msc.hook_ca02_nahash),
            ("FIELD/MPS/ND_04_A.MSC", sh2_dc_msc.hook_nd04a_deeper_neam),
            ("FIELD/MPS/ND_20_U.MSC", sh2_dc_msc.hook_nd20u_deeper_neam_exit),
        ):
            patched_msc = fn(us1.read(path))
            base_shared_items.append((path, patched_msc))
            msc_hooks_applied.append(path)
        print(
            f"        v1.1 .MSC hooks: {len(msc_hooks_applied)} US entry hooks "
            f"(Nahash + Deeper Neam) + {dc_msc_localized_strings:,} strings sanitized across {dc_msc_localized_files} DC scripts"
        )

        # A DC-only map script needs the DC's map file. The US disc has unused, older copies of the Deeper Neam floors
        # (ND_10_U-ND_13_U) whose trigger boxes, camera zones and entry points differ, so the DC scripts would run on
        # the wrong ones. Only same-size files are taken: a size change would mean the DC map also has other art.
        dc_map_files: List[str] = []
        for p in shared_dc_only:
            if not (p.startswith("FIELD/MPS/") and p.endswith(".MSC")):
                continue
            mps = p[:-4] + ".MPS"
            if mps in us1.files and mps in dc1.files:
                us_map, dc_map = us1.read(mps), dc1.read(mps)
                if us_map == dc_map:
                    continue
                if len(us_map) != len(dc_map):
                    print(f"        [Warning] Kept the US {mps}: the DC's is a different size")
                    continue
                base_shared_items.append((mps, dc_map))
                dc_map_files.append(mps)
        print(f"        DC map files for DC-only scripts: {len(dc_map_files)} ({', '.join(dc_map_files) or 'none'})")

        # World map: the name of location 45 (JU_01_U, the Sea of Woods). FIELD.BIN already has the location, and the
        # KT_03_U scene above opens it; without the name the map would show nothing for it.
        dc_world_map_names: List[str] = []
        try:
            sh2_dc_worldmap.check_location_table(patched_fb)
            wmaps = [
                (p, sh2_dc_worldmap.add_location_names(us1.read(p), dc1.read(p)))
                for p in sorted(x for x in us1.files if re.fullmatch(r"WORLDMAP/WMAP\d\.DAT", x))
            ]
            if not wmaps:
                raise sh2_dc_worldmap.WorldMapError("the US disc has no WORLDMAP/WMAP*.DAT")
            base_shared_items.extend(wmaps)
            dc_world_map_names = list(sh2_dc_worldmap.NEW_NAMES)
        except Exception as exc:
            print(f"        [Warning] Skipped the world map names: {exc}")
        print(f"        World map locations named: {', '.join(dc_world_map_names) or 'none'}")

        # The save and load screens' names for the places only the DC has (Nahash Temple, Sea of Woods).
        dc_save_names: List[str] = []
        try:
            path = sh2_dc_savelist.PATH
            base_shared_items.append((path, sh2_dc_savelist.add_save_names(us1.read(path), dc1.read(path))))
            dc_save_names = list(sh2_dc_savelist.NEW_NAMES.values())
        except Exception as exc:
            print(f"        [Warning] Skipped the save file names: {exc}")
        print(f"        Save file names added: {', '.join(dc_save_names) or 'none'}")

        base_shared_items.append(("OPENING/DEMO.LSD", dc1.read("OPENING/DEMO.LSD")))
        base_shared_items.append(("SHOP/TAILOR.DAT", patched_tailor))

        n_workers = workers if workers > 0 else min(8, max(2, os.cpu_count() or 4))
        undub_btl_count = 0
        undub_fld_count = 0
        undub_lsd_swapped = 0
        undub_lsd_skipped = 0
        undub_lsd_resampled = 0
        undub_subs_retimed = 0
        discs_done = [1] if not has_d2 else [1, 2]

        pack_hashes: Dict[str, Dict[str, object]] = {"FIELD_dc.bin": {"sha256": field_sha, "size": len(patched_fb)}}

        def build_edition_pack(ed: str) -> None:
            nonlocal undub_btl_count, undub_fld_count, undub_lsd_swapped, undub_lsd_skipped, undub_lsd_resampled
            nonlocal undub_subs_retimed
            ed_dir = os.path.join(dc_pack_root, ed)
            os.makedirs(ed_dir, exist_ok=True)
            shared_items = list(base_shared_items)
            if ed == "undub":
                for prefix in ("BTLDATA/SOUND/SE/", "FIELD/SOUND/SE/"):
                    for p in sorted(k for k in us1.files if k.startswith(prefix) and k.endswith(".SSE") and k in dc1.files):
                        ub = us1.read(p)
                        db = dc1.read(p)
                        if ub != db:
                            shared_items.append((p, patch_sse_voice_bank(ub, db)))
                            if prefix.startswith("BTLDATA"):
                                undub_btl_count += 1
                            else:
                                undub_fld_count += 1
                print(f"        UnDub voice banks queued: {undub_btl_count} battle SE + {undub_fld_count} field SE")

            shared_bin_path = os.path.join(ed_dir, "dc_shared.bin")
            shared_layout, shared_sectors, sha = write_verified_pack(shared_bin_path, shared_items)
            pack_hashes[f"{ed}/dc_shared.bin"] = {"sha256": sha, "size": shared_sectors * SECTOR}
            shared_bytes = shared_sectors * SECTOR
            print(
                f"        [{ed}] Wrote dc_pack/{ed}/dc_shared.bin: {len(shared_items)} files "
                f"({shared_bytes / (1 << 20):.1f} MiB, {shared_sectors} sectors)"
            )

            def finalize_disc_pack(
                disc_num: int,
                disc_dir: str,
                us_reader: DiscReader,
                dc_reader: DiscReader,
                dc_iso_path: str,
            ) -> Tuple[int, int]:
                nonlocal undub_lsd_swapped, undub_lsd_skipped, undub_lsd_resampled, undub_subs_retimed
                disc_tag = "disc2" if disc_num == 2 else "disc1"
                base_sec = us_reader.total_sectors
                shared_start_lba = base_sec
                disc_bin_start_lba = shared_start_lba + shared_sectors

                disc_items: List[Tuple[str, bytes]] = []
                if disc_num == 1 and "LSD/SH3_SP.LSD" in dc_reader.files:
                    disc_items.append(("LSD/SH3_SP.LSD", dc_reader.read("LSD/SH3_SP.LSD")))
                if disc_num == 2 and "LSD/N125.LSD" in dc_reader.files:
                    print("        Upgrading Disc 2 LSD/N125.LSD ('The Promise') -> DC MPEG-2 + English SBTD...")
                    disc_items.append(
                        ("LSD/N125.LSD", graft_lsd_sbtd_subtitles(dc_reader.read("LSD/N125.LSD"), us_reader.read("LSD/N125.LSD")))
                    )

                if ed == "undub":
                    lsd_keys = sorted(
                        k
                        for k in us_reader.files
                        if k.startswith("LSD/") and k in dc_reader.files and not (disc_num == 2 and k == "LSD/N125.LSD")
                    )
                    print(f"        Swapping JP cutscene voices on Disc {disc_num} ({len(lsd_keys)} cutscenes)...")

                    def _swap_one(k: str) -> Tuple[str, Optional[bytes], str]:
                        with DiscReader(disc_dir, prefer_us_orig=False) as u_loc, DiscReader(dc_iso_path, prefer_us_orig=False) as d_loc:
                            ub = u_loc.read(k)
                            db = d_loc.read(k)
                        res, st = swap_lsd_pcms_audio(ub, db)
                        if st != "swapped":
                            return k, None, st, ""
                        # The English lines move to where the Japanese lines play.
                        res, sub = sh2_dc_subtitles.retime_lsd(res, db)
                        return k, res, st, sub

                    other_rate: List[str] = []
                    with ThreadPoolExecutor(max_workers=n_workers) as ex:
                        for k, payload, st, sub in ex.map(_swap_one, lsd_keys):
                            if st == "swapped" and payload is not None:
                                disc_items.append((k, payload))
                                undub_lsd_swapped += 1
                                undub_subs_retimed += sub == "retimed"
                            elif st == "skipped_rate":
                                other_rate.append(k)
                            else:
                                undub_lsd_skipped += 1
                    # A Japanese track at another sample rate is resampled to the US rate (about a minute each, the two
                    # channels in parallel). If that fails for any reason the cutscene keeps its English voices.
                    for k in other_rate:
                        print(f"        Resampling the Japanese voices of {k} to the US sample rate...")
                        try:
                            ub = us_reader.read(k)
                            db = dc_reader.read(k)
                            res, st = swap_lsd_pcms_audio(ub, db, resample=True)
                            sub = ""
                            if st == "resampled":
                                res, sub = sh2_dc_subtitles.retime_lsd(res, db)
                        except Exception as exc:  # keep going with English audio rather than stop the whole upgrade
                            print(f"        [Warning] {k}: resampling failed ({exc}); it keeps its English voices.")
                            res, st = None, "failed"
                        if st == "resampled" and res is not None:
                            disc_items.append((k, res))
                            undub_lsd_swapped += 1
                            undub_lsd_resampled += 1
                            undub_subs_retimed += sub == "retimed"
                        else:
                            undub_lsd_skipped += 1

                disc_bin_name = f"{disc_tag}_extra.bin"
                disc_bin_path = os.path.join(ed_dir, disc_bin_name)
                disc_layout, disc_sectors, sha = write_verified_pack(disc_bin_path, disc_items)
                pack_hashes[f"{ed}/{disc_bin_name}"] = {"sha256": sha, "size": disc_sectors * SECTOR}

                tbl = PkfTable(us_reader.pkf_raw)
                want_entries: Dict[str, Tuple[int, int]] = {}
                for base_lba, layout in ((shared_start_lba, shared_layout), (disc_bin_start_lba, disc_layout)):
                    for p, rel_sec, sz in layout:
                        rpkb = p.split("/", 1)[0] + ".PKB"
                        abs_lba = base_lba + rel_sec
                        off16 = (abs_lba - us_reader.root_lba(rpkb)) << 7
                        tbl.set_or_add_file(p, off16, sz)
                        want_entries[p.upper()] = (off16, sz)

                new_pkf_bytes = tbl.serialize()
                verify_tbl = PkfTable(new_pkf_bytes)
                verify_files = verify_tbl.list_files()
                for p, (off16, sz) in want_entries.items():
                    got = verify_files.get(p)
                    if got is None or got[1] != off16 or got[2] != sz:
                        raise RuntimeError(f"PKFINFO.TBL round-trip verification failed for {p}")

                pkf_lba = disc_bin_start_lba + disc_sectors
                pkf_sectors = (len(new_pkf_bytes) + SECTOR - 1) // SECTOR
                new_total_sectors = pkf_lba + pkf_sectors

                pkf_name = f"{disc_tag}_pkfinfo.tbl"
                pkf_path = os.path.join(ed_dir, pkf_name)
                pack_hashes[f"{ed}/{pkf_name}"] = {
                    "sha256": write_verified_file(pkf_path, new_pkf_bytes),
                    "size": len(new_pkf_bytes),
                }

                old_tbl_lba, old_tbl_sz, _ = us_reader.roots["PKFINFO.TBL"]
                with open(os.path.join(disc_dir, "disc_meta.bin"), "rb") as omf:
                    orig_meta = omf.read()
                new_meta = _patch_iso_dir_and_pvd(
                    orig_meta,
                    us_reader.meta_spans,
                    old_tbl_lba,
                    old_tbl_sz,
                    pkf_lba,
                    len(new_pkf_bytes),
                    new_total_sectors,
                )
                meta_out = os.path.join(ed_dir, f"{disc_tag}_meta.bin")
                pack_hashes[f"{ed}/{disc_tag}_meta.bin"] = {
                    "sha256": write_verified_file(meta_out, new_meta),
                    "size": len(new_meta),
                }

                with open(os.path.join(disc_dir, "disc_manifest.tsv"), "r", encoding="utf-8") as omnf:
                    orig_manifest_lines = omnf.readlines()
                new_lines: List[str] = []
                for raw_line in orig_manifest_lines:
                    s = raw_line.rstrip("\r\n")
                    if s.startswith("TOTAL_SECTORS\t"):
                        cols = s.split("\t")
                        l1 = cols[3] if len(cols) >= 4 else "0"
                        new_lines.append(f"TOTAL_SECTORS\t{new_total_sectors}\tLAYER1_START\t{l1}\n")
                        continue
                    if s.startswith("FILE\t"):
                        cols = s.split("\t")
                        iso_norm = cols[4].replace("\\", "/").lstrip("/").upper() if len(cols) >= 6 else ""
                        if iso_norm == "PKFINFO.TBL":
                            continue
                        if iso_norm == "FIELD.BIN" or (len(cols) >= 6 and cols[5].replace("\\", "/").upper() == "LAYER0/FIELD.BIN"):
                            new_lines.append(
                                f"FILE\t{cols[1]}\t{cols[2]}\t{len(patched_fb)}\t{cols[4]}\t@dc_pack/FIELD_dc.bin\n"
                            )
                            continue
                    new_lines.append(raw_line)
                if shared_sectors > 0:
                    new_lines.append(
                        f"FILE\t0\t{shared_start_lba}\t{shared_sectors * SECTOR}\t__DC_SHARED__\t@dc_pack/{ed}/dc_shared.bin\n"
                    )
                if disc_sectors > 0:
                    new_lines.append(
                        f"FILE\t0\t{disc_bin_start_lba}\t{disc_sectors * SECTOR}\t__DC_DISC__\t@dc_pack/{ed}/{disc_bin_name}\n"
                    )
                new_lines.append(
                    f"FILE\t0\t{pkf_lba}\t{len(new_pkf_bytes)}\tPKFINFO.TBL\t@dc_pack/{ed}/{pkf_name}\n"
                )

                man_out = os.path.join(ed_dir, f"{disc_tag}_manifest.tsv")
                man_bytes = "".join(new_lines).encode("utf-8")
                pack_hashes[f"{ed}/{disc_tag}_manifest.tsv"] = {
                    "sha256": write_verified_file(man_out, man_bytes),
                    "size": len(man_bytes),
                }
                return len(disc_items), new_total_sectors

            d1_extra, d1_secs = finalize_disc_pack(1, d1_dir, us1, dc1, dc1_iso)
            print(f"        [{ed}] Disc 1 pack ready: {d1_extra} disc-specific file(s), {d1_secs:,} virtual sectors")
            if has_d2 and us2 is not None and dc2 is not None and dc2_iso is not None:
                d2_extra, d2_secs = finalize_disc_pack(2, d2_dir, us2, dc2, dc2_iso)
                print(f"        [{ed}] Disc 2 pack ready: {d2_extra} disc-specific file(s), {d2_secs:,} virtual sectors")

        print("  [4/5] Writing non-destructive dc_pack/ overlays (base disc1_files/disc2_files stay untouched)...")
        for ed in editions_to_build:
            build_edition_pack(ed)
        write_dc_hash_list(dc_pack_root, pack_hashes)

        available_editions = [
            cand
            for cand in ("regular", "undub")
            if os.path.isfile(os.path.join(dc_pack_root, cand, "disc1_manifest.tsv"))
            and os.path.isfile(os.path.join(dc_pack_root, cand, "disc1_meta.bin"))
        ]
        if resolved_active not in available_editions and available_editions:
            resolved_active = available_editions[0]

        meta = {
            "installed": True,
            "pack_format": "dc_pack_v2",
            "version": DC_UPGRADE_VERSION,
            "edition": resolved_active,
            "available_editions": available_editions,
            "discs_upgraded": discs_done,
            "upgraded_at": datetime.datetime.now().strftime("%Y-%m-%d %H:%M:%S"),
            "dc_only_files_added": len(dc1_only),
            "msc_hooks_applied": msc_hooks_applied,
            "dc_scenes_added": dc_scenes_added,
            "dc_menu_fixes": dc_menu_fixes,
            "dc_map_files": dc_map_files,
            "dc_world_map_names": dc_world_map_names,
            "dc_save_names": dc_save_names,
            "dc_msc_localized_files": dc_msc_localized_files,
            "dc_msc_localized_strings": dc_msc_localized_strings,
            "tailor_patches": tailor_stats,
            "undub_battle_banks": undub_btl_count,
            "undub_field_banks": undub_fld_count,
            "undub_cutscenes_swapped": undub_lsd_swapped,
            "undub_cutscenes_kept_en": undub_lsd_skipped,
            "undub_cutscenes_resampled": undub_lsd_resampled,
            "undub_subtitles_retimed": undub_subs_retimed,
            "elapsed_sec": round(time.monotonic() - t0, 2),
        }
        return meta
    finally:
        us1.close()
        dc1.close()
        if us2 is not None:
            us2.close()
        if dc2 is not None:
            dc2.close()


def _write_dc_upgrade_marker(game_dir: str, meta: Dict[str, object]) -> None:
    marker_path = os.path.join(game_dir, "dc_upgrade.json")
    marker_tmp = marker_path + ".tmp"
    with open(marker_tmp, "w", encoding="utf-8", newline="\n") as jf:
        json.dump(meta, jf, indent=2)
        jf.write("\n")
    os.replace(marker_tmp, marker_path)


def _wait_for_pid_exit(pid: int, timeout_sec: float = 10.0) -> None:
    if pid <= 0 or os.name != "nt":
        return
    SYNCHRONIZE = 0x00100000
    handle = ctypes.windll.kernel32.OpenProcess(SYNCHRONIZE, False, int(pid))
    if not handle:
        return
    try:
        ctypes.windll.kernel32.WaitForSingleObject(handle, int(timeout_sec * 1000))
    finally:
        ctypes.windll.kernel32.CloseHandle(handle)


def _relaunch_launcher(install_dir: str, launcher_exe_override: Optional[str] = None) -> bool:
    candidates = [
        launcher_exe_override or "",
        os.path.join(install_dir, "Shadow Hearts Nocturne.exe"),
        os.path.join(REPO_ROOT, "Shadow Hearts Nocturne.exe"),
    ]
    exe = next((os.path.abspath(c) for c in candidates if c and os.path.isfile(c)), "")
    if not exe:
        return False
    cwd = os.path.dirname(exe) or install_dir
    if os.name == "nt":
        try:
            rc = int(ctypes.windll.shell32.ShellExecuteW(None, "open", exe, None, cwd, 1))
            if rc > 32:
                return True
        except Exception:
            pass
    try:
        subprocess.Popen([exe], cwd=cwd)
        return True
    except OSError:
        return False


# ---------------------------------------------------------------------------
# CLI & Interactive Launcher Flow
# ---------------------------------------------------------------------------


def _ensure_portable_toolchain_on_path() -> None:
    portable = os.path.join(REPO_ROOT, "tools", "portable")
    extra = [
        os.path.join(portable, "llvm-mingw", "bin"),
        os.path.join(portable, "cmake", "bin"),
        os.path.join(portable, "ninja"),
        os.path.join(portable, "python"),
        os.path.join(portable, "mingit", "cmd"),
        os.path.join(portable, "mingit", "usr", "bin"),
    ]
    existing = [p for p in extra if os.path.isdir(p)]
    if existing:
        cur = os.environ.get("PATH", "")
        os.environ["PATH"] = os.pathsep.join(existing) + os.pathsep + cur


def main(argv: Optional[List[str]] = None) -> int:
    _ensure_portable_toolchain_on_path()
    rec_jobs, _ = ui.recommended_compile_jobs()
    ap = argparse.ArgumentParser(description="Shadow Hearts: Covenant — Native Director's Cut Permanent Upgrader")
    ap.add_argument("--install-dir", default=None, help="Nocturne install folder")
    ap.add_argument("--dc-dir", default=None, help="Folder containing JP Director's Cut ISOs (SLPS_732.14)")
    ap.add_argument("--dc1", default=None, help="Explicit path to JP Director's Cut Disc 1 ISO")
    ap.add_argument("--dc2", default=None, help="Explicit path to JP Director's Cut Disc 2 ISO")
    ap.add_argument("--edition", choices=("regular", "undub", "both"), default=None, help="regular (EN voices), undub (JP voices), or both (instant switch)")
    ap.add_argument("--active-edition", choices=("regular", "undub"), default=None, help="Active edition when --edition both is passed")
    ap.add_argument("--jobs", type=int, default=rec_jobs, help=f"Parallel compile jobs (default: {rec_jobs})")
    ap.add_argument("--skip-dll-rebuild", action="store_true", help="Patch virtual discs only without recompiling game.dll")
    ap.add_argument("--no-translate", action="store_true", help="Skip online JP->EN translation (use curated packs/cache/sanitizer only)")
    ap.add_argument("--verify", action="store_true", help="Check an existing Director's Cut install against its saved hashes, then exit")
    ap.add_argument("--skip-app-check", action="store_true", help="Skip running-app check")
    ap.add_argument("--non-interactive", action="store_true", help="Do not prompt interactively")
    ap.add_argument("--pause", action="store_true", help="Wait for keypress on exit (for standalone console windows)")
    ap.add_argument("--relaunch", action="store_true", help="Relaunch Shadow Hearts Nocturne.exe when finished")
    ap.add_argument("--wait-pid", type=int, default=0, help="Wait for launching process PID to exit first")
    ap.add_argument("--launcher-exe", default=None, help="Explicit Shadow Hearts Nocturne.exe path to relaunch")
    args = ap.parse_args(argv)

    if args.wait_pid > 0:
        _wait_for_pid_exit(args.wait_pid, timeout_sec=8.0)

    if args.verify:
        dc_pack_root = os.path.join(ui.resolve_install_dir(args.install_dir), "games", "sh2-covenant", "dc_pack")
        if not os.path.isfile(os.path.join(dc_pack_root, DC_HASH_LIST)):
            print(f"  No hash list in {dc_pack_root}. Run the upgrade once to make one.")
            return 1
        bad = verify_dc_pack_hashes(dc_pack_root)
        if bad:
            print("  These Director's Cut files are missing or changed since the upgrade wrote them:")
            for rel in bad:
                print(f"    {rel}")
            print("  Run the upgrade again to rebuild them.")
            return 1
        print("  Every Director's Cut file matches the hashes saved when it was written.")
        return 0

    interactive = not args.non_interactive
    cfg = ui.load_install_config()
    install_dir = ui.resolve_install_dir(args.install_dir)
    game_dir = os.path.join(install_dir, "games", "sh2-covenant")

    # Mirror output to portable <install_dir>/logs/last_dc_upgrade.log for the Launcher Bug Reporter
    orig_stdout, orig_stderr = sys.stdout, sys.stderr
    log_fp = None
    _ansi_re = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")

    class _LogTee:
        def __init__(self, primary, mirror):
            self._p = primary
            self._m = mirror
        def write(self, data):
            self._p.write(data)
            if self._m is not None:
                try:
                    self._m.write(_ansi_re.sub("", data))
                except Exception:
                    pass
            return len(data)
        def flush(self):
            self._p.flush()
            if self._m is not None:
                try:
                    self._m.flush()
                except Exception:
                    pass
        def isatty(self):
            return getattr(self._p, "isatty", lambda: False)()

    try:
        logs_dir = os.path.join(install_dir, "logs")
        os.makedirs(logs_dir, exist_ok=True)
        log_fp = open(os.path.join(logs_dir, "last_dc_upgrade.log"), "w", encoding="utf-8", errors="replace")
        sys.stdout = _LogTee(orig_stdout, log_fp)
        sys.stderr = _LogTee(orig_stderr, log_fp)
    except OSError:
        log_fp = None

    def _finish(code: int, pause_on_err: bool = True) -> int:
        if log_fp is not None:
            try:
                log_fp.flush()
                log_fp.close()
            except OSError:
                pass
            sys.stdout, sys.stderr = orig_stdout, orig_stderr
        if code != 0 and code != ui.EXIT_USER_CANCELLED and (args.pause or args.relaunch) and pause_on_err:
            ui.wait_for_keypress("Press any key to close...")
        elif code == 0 and args.pause and not args.relaunch:
            ui.wait_for_keypress("Press any key to close...")
        if args.relaunch:
            print("  Relaunching Shadow Hearts Nocturne.exe...")
            _relaunch_launcher(install_dir, args.launcher_exe)
        return code

    ui.print_banner(
        "SHADOW HEARTS: COVENANT — DIRECTOR'S CUT PERMANENT UPGRADE",
        f"Install: {install_dir}  |  100% Nocturne-Native Virtual-Disc Upgrade (No US ISOs Needed)",
    )

    if not os.path.isfile(os.path.join(game_dir, "disc1_files", "disc_manifest.tsv")):
        print(ui.paint(f"  [ERROR] Unpacked US Covenant not found in {game_dir}\\disc1_files\\.", ui.Style.CRIMSON))
        print("  Build Shadow Hearts: Covenant first, then run this Director's Cut upgrader.")
        return _finish(1)

    # 1. Resolve JP Director's Cut ISOs (explicit -> --dc-dir -> saved last_rom_dir -> interactive folder picker)
    dc1 = args.dc1
    dc2 = args.dc2
    search_dirs: List[str] = []
    if args.dc_dir:
        search_dirs.append(args.dc_dir)
    if cfg.get("last_rom_dir"):
        search_dirs.append(cfg["last_rom_dir"])

    for sdir in search_dirs:
        if dc1 and dc2:
            break
        found = find_dc_isos_in_folder(sdir)
        if not dc1 and 1 in found:
            dc1 = found[1]
        if not dc2 and 2 in found:
            dc2 = found[2]

    while not dc1 and interactive:
        print("\n  Locate the folder containing your Japanese Director's Cut ISOs (SLPS_732.14, Discs 1 & 2).")
        raw = input("  Press [B] to browse folder, paste folder/ISO path, or [Q] to cancel: ").strip()
        if raw.lower() in ("q", "quit", "cancel", ""):
            print("  Upgrade cancelled.")
            return _finish(ui.EXIT_USER_CANCELLED)
        if raw.lower() == "b":
            chosen = ui.pick_folder_dialog(
                "Select Folder Containing Japanese Shadow Hearts II Director's Cut ISOs",
                initial_dir=cfg.get("last_rom_dir") or "",
            )
            if not chosen:
                continue
            raw = chosen
        cleaned = raw.strip('"').strip("'")
        if os.path.isdir(cleaned):
            found = find_dc_isos_in_folder(cleaned)
            dc1 = dc1 or found.get(1)
            dc2 = dc2 or found.get(2)
            if dc1:
                cfg["last_rom_dir"] = cleaned
                ui.save_install_config(cfg)
            else:
                print(ui.paint("  No SLPS_732.14 Director's Cut ISO found in that folder.", ui.Style.YELLOW))
        elif os.path.isfile(cleaned):
            dn = probe_dc_iso(cleaned)
            if dn == 1:
                dc1 = cleaned
                siblings = find_dc_isos_in_folder(os.path.dirname(cleaned))
                dc2 = dc2 or siblings.get(2)
            elif dn == 2:
                dc2 = cleaned
                siblings = find_dc_isos_in_folder(os.path.dirname(cleaned))
                dc1 = dc1 or siblings.get(1)
            else:
                print(ui.paint("  That file is not SLPS_732.14 (JP Shadow Hearts II Director's Cut).", ui.Style.YELLOW))
        else:
            print(ui.paint(f"  Path not found: {cleaned}", ui.Style.CRIMSON))

    if not dc1:
        print(ui.paint("  [ERROR] Could not find Japanese Director's Cut Disc 1 ISO (SLPS_732.14).", ui.Style.CRIMSON))
        return _finish(1)

    # Validate explicit --dc1/--dc2 paths & auto-swap if Disc 1 and Disc 2 were passed reversed
    dn1 = probe_dc_iso(dc1)
    dn2 = probe_dc_iso(dc2) if dc2 else None
    if dn1 == 2 and dn2 == 1:
        dc1, dc2 = dc2, dc1
        dn1, dn2 = 1, 2
        print(ui.paint("  [Note] Auto-swapped Director's Cut Disc 1 & Disc 2 paths based on ISO header.", ui.Style.CYAN))
    elif dn1 is None:
        import nocturne_setup as ns  # local import to report actual serial cleanly
        actual_ser = ns.probe_ps2_iso_serial(dc1) or "unknown"
        print(ui.paint(f"  [ERROR] Selected Disc 1 ISO is not JP Director's Cut SLPS_732.14 (detected: {actual_ser}): {dc1}", ui.Style.CRIMSON))
        return _finish(1)
    elif dn1 != 1:
        print(ui.paint(f"  [ERROR] Selected Disc 1 ISO appears to be Director's Cut Disc {dn1}, not Disc 1: {dc1}", ui.Style.CRIMSON))
        return _finish(1)
    if dc2:
        if dn2 is None:
            import nocturne_setup as ns
            actual_ser2 = ns.probe_ps2_iso_serial(dc2) or "unknown"
            print(ui.paint(f"  [ERROR] Selected Disc 2 ISO is not JP Director's Cut SLPS_732.14 (detected: {actual_ser2}): {dc2}", ui.Style.CRIMSON))
            return _finish(1)
        if dn2 != 2:
            print(ui.paint(f"  [ERROR] Selected Disc 2 ISO appears to be Director's Cut Disc {dn2}, not Disc 2: {dc2}", ui.Style.CRIMSON))
            return _finish(1)

    print(f"  {ui.paint('[OK]', ui.Style.GREEN)} JP Director's Cut Disc 1 : {dc1}")
    if dc2:
        print(f"  {ui.paint('[OK]', ui.Style.GREEN)} JP Director's Cut Disc 2 : {dc2}")
    else:
        print(ui.paint("  [WARN] JP Director's Cut Disc 2 not found — only Disc 1 will be upgraded.", ui.Style.YELLOW))

    # 2. Choose Edition (Regular English Dub, UnDub JP Voices / EN Subs, or Both)
    edition = args.edition
    if not edition:
        if not interactive:
            edition = "regular"
        else:
            print("\n  Choose Director's Cut Audio Edition:")
            print(f"    [{ui.paint('1', ui.Style.GOLD)}] Regular  — English dub voices + Director's Cut content (Recommended)")
            print(f"    [{ui.paint('2', ui.Style.GOLD)}] UnDub    — Japanese voices (cutscenes, battles & field) + English subtitles")
            print(f"    [{ui.paint('3', ui.Style.GOLD)}] Both     — Build Regular & UnDub packs for instant switching in Launcher")
            while True:
                ans = input("\n  Select edition [1/2/3, default 1]: ").strip().lower()
                if ans in ("", "1", "r", "regular"):
                    edition = "regular"
                    break
                if ans in ("2", "u", "undub"):
                    edition = "undub"
                    break
                if ans in ("3", "b", "both"):
                    edition = "both"
                    break
                print("  Please enter 1, 2, or 3.")

    if not args.skip_app_check:
        if not ui.ensure_apps_closed(["nfg_ps2.exe", "nocturne_ps2.exe", "SH2C.exe"], interactive=interactive):
            return _finish(ui.EXIT_USER_CANCELLED)

    # 3. Apply non-destructive dc_pack/ virtual-disc upgrade
    try:
        meta = apply_dc_upgrade_to_virtual_discs(
            game_dir, dc1, dc2, edition=edition, allow_online_translate=not args.no_translate,
            active_edition=args.active_edition,
        )
    except Exception as exc:
        print(ui.paint(f"\n  [ERROR] Director's Cut upgrade failed: {exc}", ui.Style.CRIMSON))
        return _finish(1)

    # 4. Fast incremental game.dll rebuild (compiles BOTH vanilla & DC FIELD.BIN overlays into game.dll!)
    if not args.skip_dll_rebuild:
        print("  [5/5] Updating games/sh2-covenant/game.dll (dual-CRC vanilla + DC FIELD.BIN overlays)...")
        cmd = [
            sys.executable,
            "-u",
            os.path.join(SCRIPT_DIR, "sh2_build.py"),
            "--install-dir",
            install_dir,
            "--jobs",
            str(args.jobs),
            "--non-interactive",
            "--skip-app-check",
            "--game-dll-only",
        ]
        res = subprocess.run(cmd, cwd=REPO_ROOT)
        if res.returncode != 0:
            print(ui.paint(f"  [ERROR] game.dll rebuild failed (exit code {res.returncode}).", ui.Style.CRIMSON))
            return _finish(res.returncode)
        # Ensure engine/nfg_ps2.exe is synced to the same ABI as the freshly built game.dll
        # (no-op in ~0.1s when already up to date), and auto-rebuild any sibling PS2 game.dll
        # (SH1 / SH3) if the shared engine ABI bumped.
        ui.build_and_stage_shared_engine(install_dir, max(1, min(args.jobs, 2)), targets=["nfg_ps2"])
        ps2_eng = os.path.join(install_dir, "engine", "nfg_ps2.exe")
        eng_abi = ui.probe_engine_abi(ps2_eng, install_dir=install_dir)
        if eng_abi:
            for slug, script_name in (("sh1", "sh1_build.py"), ("sh3-ftnw", "sh3_build.py")):
                sib_dll = os.path.join(install_dir, "games", slug, "game.dll")
                if not os.path.isfile(sib_dll):
                    continue
                sib_abi = ui.probe_game_dll_abi(sib_dll, "ps2")
                if not sib_abi or sib_abi.get("abi") != eng_abi.get("abi") or sib_abi.get("layout") != eng_abi.get("layout"):
                    print(f"  [ABI sync] Rebuilding {slug}/game.dll to match engine ABI v{eng_abi.get('abi')}...")
                    sib_cmd = [
                        sys.executable, "-u", os.path.join(SCRIPT_DIR, script_name),
                        "--install-dir", install_dir, "--jobs", str(args.jobs),
                        "--non-interactive", "--skip-app-check", "--game-dll-only",
                    ]
                    sib_res = subprocess.run(sib_cmd, cwd=REPO_ROOT)
                    if sib_res.returncode != 0:
                        print(f"  [warn] Sibling ABI sync for {slug}/game.dll exited with code {sib_res.returncode}.", file=sys.stderr)

    _write_dc_upgrade_marker(game_dir, meta)

    active_disp = str(meta.get("edition", edition)).upper()
    ui.print_banner(
        f"DIRECTOR'S CUT ({active_disp}) UPGRADE COMPLETE in {meta['elapsed_sec']}s!",
        "Your saves, trophies, mods, and keys.ini are preserved. Launch Covenant from Shadow Hearts Nocturne.exe!",
    )
    return _finish(0)


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except KeyboardInterrupt:
        print("\nUpgrade cancelled by user.")
        raise SystemExit(ui.EXIT_USER_CANCELLED)
    except Exception as exc:
        print(f"\n[ERROR] {exc}", file=sys.stderr)
        raise SystemExit(1)

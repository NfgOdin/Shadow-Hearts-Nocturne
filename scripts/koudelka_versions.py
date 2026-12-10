#!/usr/bin/env python3
# Written by NFG.
"""Koudelka: bring content from the player's other Koudelka discs into their game.

Some builds of Koudelka carry things the US release does not, like the October
1999 prototype's longer cut of the disc 3 Ogden movie. This tool scans a folder of
the player's own disc images, finds the ones that carry a known extra, copies that
file straight off their disc and installs it as a Layer 1a mod under
games/koudelka/mods/<Mod>/files/, where the launcher can turn it on or off.

Nothing game-made ships with Nocturne. The catalogue below only says where each
extra lives and how big it is; every byte comes from the player's own disc.
Longer movies than the slot they replace are placed past the disc end by the
engine (see Cdrom::load_manifest), so nothing on the disc gets overwritten.

How long a movie plays is not up to the file. The movie player (BIN/MOVIE.BIN)
takes each movie's LBA and byte length from the disc's BIN/DISKNO<n>.BIN (64-byte
records from 0x10: LE32 LBA, LE32 length) and stops at frame
floor(length / 23400) - 10. A longer cut therefore also needs a DISKNO with a
bigger length, built here from the player's own installed copy.
"""
from __future__ import annotations

import argparse
import datetime
import json
import os
import shutil
import sys
import tempfile
from dataclasses import dataclass
from typing import BinaryIO, Optional

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

import koudelka_prepare as kp  # noqa: E402

SECTOR_RAW = 2352
SYNC = b"\x00" + b"\xff" * 10 + b"\x00"
MARKER_FILE = "nocturne_extra.json"


@dataclass(frozen=True)
class Extra:
    id: str
    mod_dir: str
    name: str
    description: str
    source_label: str
    source_boot_exe: str      # serial of the disc that carries it
    source_iso_path: str      # file on that disc
    source_size: int          # ISO9660 size in bytes, tells the build apart from retail
    target_disc: int          # Koudelka disc (1-4) the file replaces on
    target_iso_path: str      # file it replaces
    diskno_iso_path: str = ""  # movie list to give the new length (movies only)


CATALOGUE: tuple[Extra, ...] = (
    Extra(
        id="proto_sc10_ogden",
        mod_dir="KoudelkaPrototypeOgdenCut",
        name="Prototype Cut: Ogden Movie (Disc 3)",
        description=("The October 1999 prototype's version of the disc 3 Ogden movie (SC10). "
                     "It runs 3,425 frames against 3,251 in the release, about 12 seconds longer. "
                     "Its sound comes from that Japanese build, not the release's audio track. "
                     "Copied from your own prototype disc."),
        source_label="Koudelka JP Prototype 1999-10-16, Disc 3",
        source_boot_exe="SLPS_024.62",
        source_iso_path="MOVIE/SC10.STR",
        source_size=70_647_808,
        target_disc=3,
        target_iso_path="MOVIE/SC10.STR",
        diskno_iso_path="BIN/DISKNO3.BIN",
    ),
)


@dataclass
class Found:
    extra: Extra
    image: str
    is_chd: bool
    lba: int
    sectors: int


def _iso_files(f: BinaryIO) -> list[dict]:
    _, _, pvd = kp.read_m2_sector(f, 16)
    if pvd[0:6] != b"\x01CD001":
        return []
    root_lba = int.from_bytes(pvd[158:162], "little")
    root_sz = int.from_bytes(pvd[166:170], "little")
    return kp.walk_iso_dir(f, root_lba, root_sz)


def _norm(p: str) -> str:
    return p.replace("\\", "/").strip("/").split(";", 1)[0].upper()


def match_extras_in_bin(bin_path: str, boot_exe: str) -> list[tuple[Extra, int, int]]:
    """Return (extra, lba, sectors) for every catalogue entry this raw .bin carries."""
    wanted = [e for e in CATALOGUE if e.source_boot_exe.upper() == boot_exe.upper()]
    if not wanted:
        return []
    hits: list[tuple[Extra, int, int]] = []
    with open(bin_path, "rb") as f:
        files = {_norm(ent["iso_path"]): ent for ent in _iso_files(f)}
    for e in wanted:
        ent = files.get(_norm(e.source_iso_path))
        if ent and ent["size"] == e.source_size:
            hits.append((e, ent["lba"], ent["sectors"]))
    return hits


def scan(folders: list[str], log=print) -> list[Found]:
    """Find every catalogue extra in the given folders (raw .bin and .chd images)."""
    found: dict[str, Found] = {}
    serials = {e.source_boot_exe.upper() for e in CATALOGUE}
    for root in folders:
        if not root or not os.path.exists(root):
            continue
        paths = [root] if os.path.isfile(root) else [
            os.path.join(dp, fn) for dp, _, fns in os.walk(root) for fn in sorted(fns)]
        for path in paths:
            low = path.lower()
            if not low.endswith((".bin", ".chd")):
                continue
            info = kp.probe_psx_bin(path) if low.endswith(".bin") else kp.probe_psx_chd(path)
            if not info or info.get("boot_exe", "").upper() not in serials:
                continue
            if info.get("is_chd"):
                tmp = tempfile.mkdtemp(prefix="nocturne_kdl_versions_")
                try:
                    tmp_bin = os.path.join(tmp, "disc.bin")
                    kp._decompress_psx_chd_to_bin(path, tmp_bin)
                    hits = match_extras_in_bin(tmp_bin, info["boot_exe"])
                finally:
                    shutil.rmtree(tmp, ignore_errors=True)
            else:
                hits = match_extras_in_bin(path, info["boot_exe"])
            for e, lba, secs in hits:
                if e.id not in found:
                    found[e.id] = Found(e, path, bool(info.get("is_chd")), lba, secs)
                    log(f"  Found {e.name} on {os.path.basename(path)}")
    return list(found.values())


def _copy_raw_sectors(bin_path: str, lba: int, sectors: int, out_path: str) -> None:
    tmp_out = out_path + ".part"
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    with open(bin_path, "rb") as src, open(tmp_out, "wb") as dst:
        src.seek(lba * SECTOR_RAW)
        for i in range(sectors):
            raw = src.read(SECTOR_RAW)
            if len(raw) != SECTOR_RAW or raw[0:12] != SYNC or raw[15] != 2:
                raise ValueError(f"sector {lba + i} is not a Mode 2 sector; the image may be damaged or not raw 2352")
            dst.write(raw)
    os.replace(tmp_out, out_path)


# The release's movie player stops at frame floor(length / 23400) - 10 (BIN/MOVIE.BIN,
# the call that starts a movie from its DISKNO record). For the release that lands 11 to
# 16 frames before each movie's last frame; the opening movie, which has its stop frame
# written into the code, stops 12 before. A new cut gets the same 12-frame margin.
STOP_DIVISOR = 23400
STOP_BIAS = 10
STOP_MARGIN = 12
DISKNO_RECORDS_AT = 0x10
DISKNO_RECORD_SIZE = 0x40
XA_SECTOR_BYTES = 2336


def last_str_frame(path: str) -> int:
    """Highest STR video frame number in a raw 2352-byte stream (0 if none)."""
    last = 0
    with open(path, "rb") as f:
        while True:
            raw = f.read(SECTOR_RAW)
            if len(raw) < SECTOR_RAW:
                break
            if raw[24:26] == b"\x60\x01":
                last = max(last, int.from_bytes(raw[32:36], "little"))
    return last


def stop_length_for(last_frame: int) -> int:
    """A DISKNO byte length (a whole number of 2336-byte sectors) that makes the movie
    player stop STOP_MARGIN frames before last_frame."""
    want = last_frame - STOP_MARGIN
    if want < 1:
        raise ValueError(f"movie is too short ({last_frame} frames)")
    lo = (want + STOP_BIAS) * STOP_DIVISOR
    length = -(-lo // XA_SECTOR_BYTES) * XA_SECTOR_BYTES
    assert length // STOP_DIVISOR - STOP_BIAS == want
    return length


def patch_diskno(diskno: bytes, movie_lba: int, new_length: int) -> bytes:
    """Return diskno with the length of the record for movie_lba replaced."""
    out = bytearray(diskno)
    hits = [off for off in range(DISKNO_RECORDS_AT, len(out) - 7, DISKNO_RECORD_SIZE)
            if int.from_bytes(out[off:off + 4], "little") == movie_lba]
    if len(hits) != 1:
        raise ValueError(f"the movie list has {len(hits)} records for LBA {movie_lba}, expected 1")
    out[hits[0] + 4:hits[0] + 8] = new_length.to_bytes(4, "little")
    return bytes(out)


def read_installed_file(disc_files_dir: str, disc: int, iso_path: str) -> tuple[int, bytes]:
    """(lba, bytes) of one file from the player's installed Koudelka (disc_files/)."""
    manifest = os.path.join(disc_files_dir, "disc_manifest.tsv")
    want = _norm(iso_path)
    with open(manifest, "r", encoding="utf-8") as mf:
        for line in mf:
            cols = line.rstrip("\r\n").split("\t")
            if len(cols) >= 8 and cols[0] == "FILE" and int(cols[1]) == disc and _norm(cols[6]) == want:
                lba, size, mode = int(cols[2]), int(cols[4]), cols[5]
                if mode != "F1":
                    return lba, b""
                with open(os.path.join(disc_files_dir, cols[7]), "rb") as f:
                    data = f.read()
                if len(data) != size:
                    raise ValueError(f"{iso_path} in your install is {len(data)} bytes, expected {size}")
                return lba, data
    raise FileNotFoundError(f"disc {disc} {iso_path} is not in your Koudelka install")


def install(found: Found, mods_dir: str, log=print, disc_files_dir: Optional[str] = None) -> str:
    """Copy one extra off the player's disc into its own Layer 1a mod. Returns the mod folder.

    disc_files_dir is the installed games/koudelka/disc_files; movie extras need it for
    the movie list. The mod is built in a side folder and swapped in only when complete.
    """
    e = found.extra
    mod_root = os.path.join(mods_dir, e.mod_dir)
    marker = os.path.join(mod_root, MARKER_FILE)
    if os.path.isdir(mod_root) and not os.path.isfile(marker):
        raise RuntimeError(f"{mod_root} exists and was not made by this tool; leaving it alone")
    if disc_files_dir is None:
        disc_files_dir = os.path.join(os.path.dirname(os.path.abspath(mods_dir)), "disc_files")
    stage = mod_root + ".new"
    shutil.rmtree(stage, ignore_errors=True)
    try:
        _build_mod(found, stage, disc_files_dir, log)
        old = mod_root + ".old"
        shutil.rmtree(old, ignore_errors=True)
        if os.path.isdir(mod_root):
            os.replace(mod_root, old)
        os.replace(stage, mod_root)
        shutil.rmtree(old, ignore_errors=True)
    finally:
        shutil.rmtree(stage, ignore_errors=True)
    log(f"  Installed {e.name} -> {mod_root}")
    return mod_root


def _build_mod(found: Found, mod_root: str, disc_files_dir: str, log) -> None:
    e = found.extra
    marker = os.path.join(mod_root, MARKER_FILE)
    out_file = os.path.join(mod_root, "files", *e.target_iso_path.split("/"))
    if found.is_chd:
        tmp = tempfile.mkdtemp(prefix="nocturne_kdl_versions_")
        try:
            tmp_bin = os.path.join(tmp, "disc.bin")
            kp._decompress_psx_chd_to_bin(found.image, tmp_bin)
            _copy_raw_sectors(tmp_bin, found.lba, found.sectors, out_file)
        finally:
            shutil.rmtree(tmp, ignore_errors=True)
    else:
        _copy_raw_sectors(found.image, found.lba, found.sectors, out_file)
    stop_length = 0
    if e.diskno_iso_path:
        movie_lba, _ = read_installed_file(disc_files_dir, e.target_disc, e.target_iso_path)
        _, diskno = read_installed_file(disc_files_dir, e.target_disc, e.diskno_iso_path)
        if not diskno:
            raise ValueError(f"{e.diskno_iso_path} in your install is not a plain data file")
        stop_length = stop_length_for(last_str_frame(out_file))
        diskno_out = os.path.join(mod_root, "files", *e.diskno_iso_path.split("/"))
        os.makedirs(os.path.dirname(diskno_out), exist_ok=True)
        with open(diskno_out, "wb") as fp:
            fp.write(patch_diskno(diskno, movie_lba, stop_length))
    manifest = {
        "id": f"kdl_extra_{e.id}",
        "name": e.name,
        "version": "1.0.0",
        "author": "Nocturne (made from your own disc)",
        "game": "koudelka",
        "coop_safe": False,
        "optional": True,
        "default_enabled": True,
        "category": "Content",
        "description": e.description,
    }
    with open(os.path.join(mod_root, "mod.json"), "w", encoding="utf-8") as fp:
        json.dump(manifest, fp, indent=2)
        fp.write("\n")
    with open(marker, "w", encoding="utf-8") as fp:
        json.dump({
            "extra": e.id,
            "source": e.source_label,
            "source_image": os.path.basename(found.image),
            "source_file": e.source_iso_path,
            "sectors": found.sectors,
            "target_disc": e.target_disc,
            "target_file": e.target_iso_path,
            "movie_list": e.diskno_iso_path,
            "movie_list_length": stop_length,
            "made": datetime.datetime.now().isoformat(timespec="seconds"),
        }, fp, indent=2)
        fp.write("\n")


def main(argv: Optional[list[str]] = None) -> int:
    ap = argparse.ArgumentParser(description="Bring content from your other Koudelka discs into your game")
    ap.add_argument("--install-dir", default=None, help="Nocturne install folder")
    ap.add_argument("--game-dir", default=None, help="Explicit games/koudelka folder (tests)")
    ap.add_argument("--source", action="append", default=[], help="Folder or disc image to scan (repeatable)")
    ap.add_argument("--list", action="store_true", help="Only list what was found")
    ap.add_argument("--non-interactive", action="store_true", help="Never prompt")
    ap.add_argument("--pause", action="store_true", help="Wait for a key before closing")
    args = ap.parse_args(argv)

    import nocturne_ui as ui  # only needed for the interactive run

    def finish(code: int) -> int:
        if args.pause:
            ui.wait_for_keypress("Press any key to close...")
        return code

    if args.game_dir:
        game_dir = args.game_dir
    else:
        game_dir = os.path.join(ui.resolve_install_dir(args.install_dir), "games", "koudelka")
    ui.print_banner("KOUDELKA: CONTENT FROM OTHER VERSIONS",
                    "Copies extras from your own discs into your game as mods you can turn off")
    if not os.path.isdir(game_dir):
        print(ui.paint(f"  [ERROR] Koudelka is not installed at {game_dir}. Build it first.", ui.Style.CRIMSON))
        return finish(1)

    sources = list(args.source)
    cfg = ui.load_install_config()
    if not sources and cfg.get("last_kdl_versions_dir"):
        sources.append(cfg["last_kdl_versions_dir"])
    if not sources and not args.non_interactive:
        print("  Pick the folder that holds your other Koudelka disc images (.bin/.cue or .chd).")
        chosen = ui.pick_folder_dialog("Folder with your other Koudelka discs")
        if chosen:
            sources.append(chosen)
    if not sources:
        print("  No folder given. Nothing to do.")
        return finish(ui.EXIT_USER_CANCELLED)

    print("  Known extras:")
    for e in CATALOGUE:
        print(f"    {e.name}  (from {e.source_label})")
    print("\n  Scanning...")
    found = scan(sources)
    if not found:
        print("  None of your discs carry an extra this tool knows yet.")
        return finish(0)
    if args.list:
        return finish(0)

    mods_dir = os.path.join(game_dir, "mods")
    failures = 0
    for item in found:
        try:
            install(item, mods_dir, disc_files_dir=os.path.join(game_dir, "disc_files"))
        except Exception as exc:  # report and keep going with the rest
            failures += 1
            print(ui.paint(f"  [ERROR] {item.extra.name}: {exc}", ui.Style.CRIMSON))
    if not args.source and sources:
        cfg["last_kdl_versions_dir"] = sources[0]
        ui.save_install_config(cfg)
    print("\n  Done. Turn each extra on or off in the launcher, under Mods & Packs, System Health\n"
          "  (or Settings, Advanced & Maintenance). It applies the next time you start Koudelka.")
    return finish(1 if failures else 0)


if __name__ == "__main__":
    sys.exit(main())

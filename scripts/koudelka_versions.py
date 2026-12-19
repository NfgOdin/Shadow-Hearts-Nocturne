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

The prototype's movies have Japanese subtitles drawn into the picture, the US ones do
not. Where both cuts show the same frame, the tool can take the picture from the player's
own US movie instead and keep the prototype's sound and length (see build_clean_str).
"""
from __future__ import annotations

import argparse
import datetime
import hashlib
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
class CleanCut:
    """How to take subtitles out of an extra movie with frames from the installed release.

    Frame N of the extra shows the same picture as release frame N - offset, except in the
    keep ranges (first, last), which only the extra has. The hashes are of the raw 2352-byte
    streams this was measured on, so a different dump is refused instead of cut wrongly.
    """
    offset: int
    keep: tuple[tuple[int, int], ...]
    extra_sha256: str
    release_sha256: str
    name: str
    description: str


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
    clean: Optional[CleanCut] = None  # set when the subtitles can be taken out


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
        clean=CleanCut(
            offset=174,
            keep=((1, 174), (257, 293)),
            extra_sha256="41e1fa52b175e8821bfb3cf0149440216c3fbef597b814399ffef98412855f6d",
            release_sha256="94cfa071166f2f9e7870da59f976a832b7203168fd83027c4c25f47d6737b49f",
            name="Prototype Cut: Ogden Movie (No Subtitles)",
            description=("The October 1999 prototype's version of the disc 3 Ogden movie (SC10), without its "
                         "Japanese subtitles. It runs about 12 seconds longer than the release. The sound comes "
                         "from that Japanese build. Made from your own prototype disc and your installed game."),
        ),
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


def _is_video(raw: bytes) -> bool:
    return raw[24:26] == b"\x60\x01"


def _video_frames(stream: bytes) -> dict[int, list[int]]:
    """STR frame number -> the sector indexes that carry it, in stream order."""
    frames: dict[int, list[int]] = {}
    for i in range(len(stream) // SECTOR_RAW):
        at = i * SECTOR_RAW
        if stream[at + 24:at + 26] == b"\x60\x01":
            frames.setdefault(int.from_bytes(stream[at + 32:at + 36], "little"), []).append(i)
    for n, secs in frames.items():
        want = int.from_bytes(stream[secs[0] * SECTOR_RAW + 30:secs[0] * SECTOR_RAW + 32], "little")
        if len(secs) != want:
            raise ValueError(f"video frame {n} has {len(secs)} sectors, expected {want}")
    return frames


def build_clean_str(extra: bytes, release: bytes, cut: CleanCut) -> bytes:
    """The extra movie with its picture taken from the release wherever both show the same frame.

    Nothing is re-encoded. Audio sectors stay where they are, so the sound keeps its timing.
    Frames take 8 or 9 sectors and the two cuts do not agree on which, so the video sectors
    are laid down again in order in the places between the audio, rather than frame for frame.
    """
    ours, theirs = _video_frames(extra), _video_frames(release)
    last = max(ours)
    sectors: list[tuple[bytes, int]] = []
    for n in range(1, last + 1):
        kept = any(a <= n <= b for a, b in cut.keep)
        stream, secs = (extra, ours.get(n)) if kept else (release, theirs.get(n - cut.offset))
        if not secs:
            raise ValueError(f"no picture for movie frame {n}")
        sectors += [(stream[i * SECTOR_RAW:(i + 1) * SECTOR_RAW], n) for i in secs]

    out = bytearray(extra)
    # Sub-mode bit 2 marks XA audio (psx-spx, "CDROM XA Subheader").
    free = [i for i in range(len(extra) // SECTOR_RAW) if not extra[i * SECTOR_RAW + 18] & 0x04]
    if len(sectors) > len(free):
        raise ValueError(f"the movie needs {len(sectors)} video sectors but has room for {len(free)}")
    for i, (raw, n) in zip(free, sectors):
        at = i * SECTOR_RAW
        out[at + 16:at + SECTOR_RAW] = raw[16:]  # the 16-byte sync and address belong to the place
        # The frame number is in the data, so the copied EDC/ECC no longer match. The engine
        # serves sectors as they are and does not check them.
        out[at + 32:at + 36] = n.to_bytes(4, "little")
    for i in free[len(sectors):]:
        at = i * SECTOR_RAW
        if _is_video(out[at:at + SECTOR_RAW]):  # leftover of the old layout
            out[at + 24:at + SECTOR_RAW] = bytes(SECTOR_RAW - 24)
    return bytes(out)


def _check_sha256(data: bytes, want: str, what: str) -> None:
    if hashlib.sha256(data).hexdigest() != want:
        raise ValueError(f"{what} is not the version this was made for, so the subtitles can't be taken out. "
                         "Run the import again and keep the subtitles")


def remove_subtitles(movie_path: str, extra: Extra, disc_files_dir: str) -> None:
    """Rewrite an extracted extra movie in place without its subtitles."""
    assert extra.clean is not None
    with open(movie_path, "rb") as f:
        ours = f.read()
    _check_sha256(ours, extra.clean.extra_sha256, f"the movie on your {extra.source_label}")
    with open(_installed_row(disc_files_dir, extra.target_disc, extra.target_iso_path)[3], "rb") as f:
        release = f.read()
    _check_sha256(release, extra.clean.release_sha256, f"{extra.target_iso_path} in your install")
    clean = build_clean_str(ours, release, extra.clean)
    with open(movie_path, "wb") as f:
        f.write(clean)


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


def _installed_row(disc_files_dir: str, disc: int, iso_path: str) -> tuple[int, int, str, str]:
    """(lba, size, mode, path on disk) of one file in the player's installed Koudelka (disc_files/)."""
    manifest = os.path.join(disc_files_dir, "disc_manifest.tsv")
    want = _norm(iso_path)
    with open(manifest, "r", encoding="utf-8") as mf:
        for line in mf:
            cols = line.rstrip("\r\n").split("\t")
            if len(cols) >= 8 and cols[0] == "FILE" and int(cols[1]) == disc and _norm(cols[6]) == want:
                return int(cols[2]), int(cols[4]), cols[5], os.path.join(disc_files_dir, cols[7])
    raise FileNotFoundError(f"disc {disc} {iso_path} is not in your Koudelka install")


def read_installed_file(disc_files_dir: str, disc: int, iso_path: str) -> tuple[int, bytes]:
    """(lba, bytes) of one plain data file from the player's install; no bytes for raw streams."""
    lba, size, mode, path = _installed_row(disc_files_dir, disc, iso_path)
    if mode != "F1":
        return lba, b""
    with open(path, "rb") as f:
        data = f.read()
    if len(data) != size:
        raise ValueError(f"{iso_path} in your install is {len(data)} bytes, expected {size}")
    return lba, data


def install(found: Found, mods_dir: str, log=print, disc_files_dir: Optional[str] = None,
            subtitles: bool = True) -> str:
    """Copy one extra off the player's disc into its own Layer 1a mod. Returns the mod folder.

    disc_files_dir is the installed games/koudelka/disc_files; movie extras need it for
    the movie list. subtitles=False takes burned-in subtitles out where the extra supports it.
    The mod is built in a side folder and swapped in only when complete.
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
        _build_mod(found, stage, disc_files_dir, log, subtitles)
        old = mod_root + ".old"
        shutil.rmtree(old, ignore_errors=True)
        if os.path.isdir(mod_root):
            os.replace(mod_root, old)
        os.replace(stage, mod_root)
        shutil.rmtree(old, ignore_errors=True)
    finally:
        shutil.rmtree(stage, ignore_errors=True)
    log(f"  Installed {e.clean.name if e.clean and not subtitles else e.name} -> {mod_root}")
    return mod_root


def _build_mod(found: Found, mod_root: str, disc_files_dir: str, log, subtitles: bool = True) -> None:
    e = found.extra
    clean = e.clean if not subtitles else None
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
    if clean:
        log("  Taking the subtitles out...")
        remove_subtitles(out_file, e, disc_files_dir)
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
        "name": clean.name if clean else e.name,
        "version": "1.0.0",
        "author": "Nocturne (made from your own disc)",
        "game": "koudelka",
        "coop_safe": False,
        "optional": True,
        "default_enabled": True,
        "category": "Content",
        "description": clean.description if clean else e.description,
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
            "subtitles": clean is None,
            "made": datetime.datetime.now().isoformat(timespec="seconds"),
        }, fp, indent=2)
        fp.write("\n")


def ask_subtitles(extra: Extra) -> bool:
    """True to keep the subtitles. Enter takes them out; with no input to read they stay."""
    print(f"\n  {extra.name} has Japanese subtitles in the picture. The voices are Japanese either way.")
    print("    [1] Without subtitles (picture from your US disc where it is the same)")
    print("    [2] With the original subtitles")
    while True:
        try:
            answer = input("  Choose 1 or 2 [1]: ").strip()
        except EOFError:
            return True
        if answer in ("", "1"):
            return False
        if answer == "2":
            return True


def main(argv: Optional[list[str]] = None) -> int:
    ap = argparse.ArgumentParser(description="Bring content from your other Koudelka discs into your game")
    ap.add_argument("--install-dir", default=None, help="Nocturne install folder")
    ap.add_argument("--game-dir", default=None, help="Explicit games/koudelka folder (tests)")
    ap.add_argument("--source", action="append", default=[], help="Folder or disc image to scan (repeatable)")
    ap.add_argument("--list", action="store_true", help="Only list what was found")
    ap.add_argument("--subtitles", choices=("keep", "remove"), default=None,
                    help="Burned-in subtitles of imported movies (default: ask, or keep with --non-interactive)")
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
        keep = True
        if item.extra.clean:
            if args.subtitles:
                keep = args.subtitles == "keep"
            elif not args.non_interactive:
                keep = ask_subtitles(item.extra)
        try:
            install(item, mods_dir, disc_files_dir=os.path.join(game_dir, "disc_files"), subtitles=keep)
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

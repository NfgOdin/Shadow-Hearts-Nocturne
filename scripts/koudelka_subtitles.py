#!/usr/bin/env python3
# Written by NFG.
"""Koudelka: make English subtitles on the player's own PC, from the voices on their own discs.

The US release has no subtitles and its script is not ours to share, so Nocturne ships none. This tool
reads the voices of the real-time cutscenes (MOVIE/SCxx_0.MCF) and the movies (MOVIE/SCxx.STR) out of the
player's installed game, sound only, lets whisper.cpp turn them into text on their PC, and writes one .srt per scene to games/koudelka/subtitles/en/,
where host/kdl_subtitles.hpp picks them up. Nothing is uploaded and nothing game-made ships with Nocturne.

Files the player made always win: a scene with a file in subtitles/custom/ is left out, and a file in
subtitles/en/ that this tool did not write, or that was edited since, is never replaced.

whisper.cpp and its English model come straight from their own project pages after the player agrees, about
500 MB, pinned by SHA-256. They go to tools/portable/whisper/.

Voice format (measured, 2026-12-19): every 2048-byte sector with type 4 at +2 is sound, channel at +0x27,
105 SPU-ADPCM blocks from +0x40, 44,100 Hz. One sector per channel lasts 1/15 s.
Movies carry standard XA sound: 37,800 Hz stereo, one 2352-byte sector in eight. Pictures are never decoded.
"""
from __future__ import annotations

import argparse
import array
import concurrent.futures
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import time
import urllib.error
import urllib.request
import wave
import zipfile
from dataclasses import dataclass
from typing import Callable, Iterable, Optional

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

# --- What gets downloaded -------------------------------------------------------------------------


@dataclass(frozen=True)
class Download:
    name: str
    url: str
    file: str
    size: int
    sha256: str


ENGINE = Download(
    "Whisper (whisper.cpp b5907)",
    "https://github.com/ggml-org/whisper.cpp/releases/download/b5907/whisper-bin-x64.zip",
    "whisper-bin-x64.zip", 9_168_428,
    "ecca07b277d943e9b9f4712856a144b857271a6b333104e511e1988e80db582b")
MODEL = Download(
    "English speech model (small.en)",
    "https://huggingface.co/ggerganov/whisper.cpp/resolve/5359861c739e955e79d9a303bcbc70fb988958b1/ggml-small.en.bin",
    "ggml-small.en.bin", 487_614_201,
    "c6138d6d58ecc8322097e0f987c32f1be8bb0a18532a3f88f734d1bbf9c41e5d")

ENGINE_EXE = "whisper-cli.exe"
# The release zip also carries tests, servers and other tools. Only these are unpacked.
ENGINE_FILES = re.compile(r"(whisper-cli\.exe|whisper\.dll|ggml(-base|-cpu-[a-z0-9]+)?\.dll)$", re.I)
VC_RUNTIME = ("msvcp140.dll", "vcruntime140.dll", "vcruntime140_1.dll", "vcomp140.dll")
VC_RUNTIME_URL = "https://aka.ms/vs/17/release/vc_redist.x64.exe"

# Raise when the text or the timing would come out different, so a re-run makes the files again.
MAKER_VERSION = 1

# Names the model would not know how to spell.
NAME_HINT = ("Koudelka, Edward, Father James O'Flaherty, Charlotte, Ogden, Bessy, Roger Bacon, Elaine, Patrick, "
             "Nemeton Monastery, Hanover, Ahlden Castle, Emigre Document, Heinrich Khunrath, "
             "Amphitheatrum Sapientiae Aeternae, Branwen.")

WHY = """\
  The US version of Koudelka has no subtitles, and its script isn't ours to share, so Nocturne
  doesn't include any. Instead, your PC can listen to the voices from your own discs and write
  the subtitles itself. The voices and the subtitles stay on your PC.

  Already have your own .srt files? You don't need this. Put them in
  games/koudelka/subtitles/custom/, one file per scene (SC01_0.srt for a cutscene, SC01.srt for a movie).
"""

# --- Voices out of a cutscene file ----------------------------------------------------------------

MCF_SECTOR = 2048
VOICE_RATE = 44_100
VOICE_BLOCKS = 105
VOICE_AT = 0x40
_POS = (0, 60, 115, 98, 122)
_NEG = (0, 0, -52, -55, -60)
_LOW_HIGH = [((b & 15) - ((b & 8) << 1), (b >> 4) - ((b >> 4 & 8) << 1)) for b in range(256)]


def _decode_blocks(data: bytes, at: int, count: int, state: list[int], out: array.array) -> None:
    """SPU-ADPCM, 16 bytes to 28 samples. state holds the last two samples between calls."""
    a, b = state
    add = out.append
    for o in range(at, at + count * 16, 16):
        head = data[o]
        shift = head & 15
        gain = 1 << (12 - shift if shift <= 12 else 3)
        filt = min(head >> 4, 4)
        f0, f1 = _POS[filt], _NEG[filt]
        for byte in data[o + 2:o + 16]:
            for nib in _LOW_HIGH[byte]:
                v = nib * gain + ((a * f0 + b * f1 + 32) >> 6)
                if v > 32767:
                    v = 32767
                elif v < -32768:
                    v = -32768
                b = a
                a = v
                add(v)
    state[0], state[1] = a, b


def decode_voices(mcf: bytes, stop: Optional[Callable[[], bool]] = None) -> array.array:
    """The sound of a real-time cutscene, both channels mixed to one, 44.1 kHz 16-bit."""
    chans = (array.array("h"), array.array("h"))
    states = ([0, 0], [0, 0])
    for off in range(0, len(mcf) - MCF_SECTOR + 1, MCF_SECTOR):
        if mcf[off:off + 2] != b"\x60\x01":
            raise ValueError(f"sector {off // MCF_SECTOR} is not a cutscene sector")
        if mcf[off + 2] != 4:
            continue
        if mcf[off + 0x20:off + 0x24] != b"strm" or mcf[off + 0x27] > 1:
            raise ValueError(f"sector {off // MCF_SECTOR} has an unknown sound header")
        if stop and stop():
            raise InterruptedError
        ch = mcf[off + 0x27]
        _decode_blocks(mcf, off + VOICE_AT, VOICE_BLOCKS, states[ch], chans[ch])
    if not chans[0]:
        raise ValueError("no sound found")
    if not chans[1]:
        return chans[0]
    return array.array("h", [(x + y) >> 1 for x, y in zip(*chans)])


RAW_SECTOR = 2352
MOVIE_RATE = 37_800
_XA_AUDIO = 0x04       # submode bit
_XA_STEREO_37800 = 1   # coding byte: 4-bit samples, stereo, 37,800 Hz


def decode_movie_sound(raw: bytes, stop: Optional[Callable[[], bool]] = None) -> array.array:
    """The sound of a movie, both channels mixed to one, 37.8 kHz 16-bit."""
    chans = (array.array("h"), array.array("h"))
    states = [[0, 0], [0, 0]]
    for off in range(0, len(raw) - RAW_SECTOR + 1, RAW_SECTOR):
        if not raw[off + 18] & _XA_AUDIO:
            continue
        if raw[off + 19] != _XA_STEREO_37800:
            raise ValueError(f"sector {off // RAW_SECTOR} has an unknown sound format")
        if stop and stop():
            raise InterruptedError
        for group in range(off + 24, off + 24 + 18 * 128, 128):
            for unit in range(8):
                head = raw[group + 4 + unit]
                shift = head & 15
                gain = 1 << (12 - shift if shift <= 12 else 3)
                filt = head >> 4 & 3
                f0, f1 = _POS[filt], _NEG[filt]
                side = unit & 1
                a, b = states[side]
                add = chans[side].append
                for byte in raw[group + 16 + (unit >> 1):group + 128:4]:
                    v = _LOW_HIGH[byte][side] * gain + ((a * f0 + b * f1 + 32) >> 6)
                    if v > 32767:
                        v = 32767
                    elif v < -32768:
                        v = -32768
                    b = a
                    a = v
                    add(v)
                states[side] = [a, b]
    if not chans[0]:
        raise ValueError("no sound found")
    return array.array("h", [(x + y) >> 1 for x, y in zip(*chans)])


def write_wav(path: str, samples: array.array, rate: int = VOICE_RATE) -> None:
    if sys.byteorder == "big":
        samples = array.array("h", samples)
        samples.byteswap()
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(samples.tobytes())


# --- Text to subtitle lines -----------------------------------------------------------------------

MAX_CHARS = 84         # two lines on screen
MAX_SECONDS = 7.0
MAX_WORD = 2.0         # the tool sometimes times the mark after a word many seconds too late
PAUSE = 1.0            # a silence this long starts a new subtitle
PAUSE_FRAGMENT = 2.5   # in the first few words of a sentence the speaker may wait longer, keep those together
FRAGMENT_CHARS = 20
MIN_SECONDS = 1.2
CHARS_PER_SECOND = 17.0
GAP = 8.0              # seconds without a line that count as a gap
DROP_BELOW = 0.45      # average word confidence: below this the line is a guess, leave it out
CHECK_BELOW = 0.70     # below this it goes on the list of lines to check


@dataclass
class Word:
    text: str
    start: float
    end: float
    conf: float


@dataclass
class Line:
    start: float
    end: float
    text: str
    conf: float


# What the model likes to write over music, learned from video captions.
_STOCK = re.compile(r"thank(s| you)( so much| very much)? for watching|\bsubscribe\b|subtitles by", re.I)
_NOT_SPEECH = re.compile(r"\[[^\]]*\]|\([^)]*\)|\*[^*]*\*|[\u266a\u266b]+")
# The model writes her name a new way every time, even with the hint.
_KOUDELKA = re.compile(r"\b[ck](?:a|o|u|ou|oo)dd?[aei]ll?[ck]?ka\b|\bkudau?ka\b|\bkaedelka\b", re.I)
_SENTENCE_END = re.compile(r"[.?!\u2026]+[\"'\u201d\u2019)]*$|[-\u2013\u2014]$")
_ABBREVIATION = re.compile(r"^(mr|mrs|ms|dr|st)\.$", re.I)


def words_from_json(doc: dict) -> list[Word]:
    """Words with times from whisper.cpp's full JSON. t_dtw (hundredths of a second) is the measured time of a token."""
    words: list[Word] = []
    confs: list[list[float]] = []
    last = 0.0
    for seg in doc.get("transcription", []):
        fresh = True
        for tok in seg.get("tokens", []):
            text = tok.get("text", "")
            if not text or text.strip().startswith(("[_", "<|")):
                continue
            at = tok.get("t_dtw", -1) / 100.0
            if at < 0.0:
                at = tok.get("offsets", {}).get("from", 0) / 1000.0
            at = last = max(last, at)
            p = float(tok.get("p", 0.0))
            if words and not fresh and not text.startswith(" "):
                words[-1].text += text
                words[-1].end = at
                confs[-1].append(p)
            else:
                words.append(Word(text.strip(), at, at, p))
                confs.append([p])
            fresh = False
    for w, c in zip(words, confs):
        w.conf = sum(c) / len(c)
        w.end = min(w.end, w.start + MAX_WORD)
    return [w for w in words if w.text]


def _drop_sound_notes(words: list[Word]) -> list[Word]:
    """Take out "[door opens]", "(sighs)" and "*music*", which can be several words long."""
    out: list[Word] = []
    i = 0
    while i < len(words):
        close = {"[": "]", "(": ")", "*": "*"}.get(words[i].text[0])
        if close:
            end = next((j for j in range(i, min(i + 12, len(words))) if close in words[j].text[1 if j == i else 0:]), None)
            if end is not None:
                i = end + 1
                continue
        out.append(words[i])
        i += 1
    return out


def _text(words: list[Word]) -> str:
    t = _NOT_SPEECH.sub(" ", " ".join(w.text for w in words))
    t = _KOUDELKA.sub("Koudelka", re.sub(r"\s+", " ", t).strip())
    return re.sub(r"^[-\u2013\u2014]+\s*", "", t)


def _split_long(words: list[Word]) -> list[list[Word]]:
    """Cut at a comma or the longest breath near the middle until every piece fits."""
    if len(words) < 2 or (len(_text(words)) <= MAX_CHARS and words[-1].end - words[0].start <= MAX_SECONDS):
        return [words]
    total = max(1, len(_text(words)))
    best, best_score, used = 1, -1e9, 0
    for i in range(1, len(words)):
        used += len(words[i - 1].text) + 1
        score = min(words[i].start - words[i - 1].end, 1.0) * 0.6 - abs(used / total - 0.5)
        if words[i - 1].text[-1] in ",;:":
            score += 0.3
        if score > best_score:
            best, best_score = i, score
    return _split_long(words[:best]) + _split_long(words[best:])


def make_lines(words: list[Word]) -> tuple[list[Line], list[Line]]:
    """(subtitles, lines to check). Dropped guesses are on the check list too, with no text in the subtitles."""
    chunks: list[list[Word]] = []
    for w in _drop_sound_notes(words):
        prev = chunks[-1][-1] if chunks else None
        pause = PAUSE_FRAGMENT if prev and len(_text(chunks[-1])) < FRAGMENT_CHARS else PAUSE
        if (prev is None or w.start - prev.end > pause
                or (_SENTENCE_END.search(prev.text) and not _ABBREVIATION.match(prev.text))):
            chunks.append([w])
        else:
            chunks[-1].append(w)
    # One or two words, then a long pause in mid sentence: the model heard them too early. Put them next to the rest.
    for i in range(len(chunks) - 2, -1, -1):
        c, rest = chunks[i], chunks[i + 1]
        if len(c) <= 2 and not _SENTENCE_END.search(c[-1].text) and rest[0].start - c[-1].end < GAP:
            at = rest[0].start - 0.3 * len(c)
            chunks[i:i + 2] = [[Word(w.text, max(w.start, at), max(w.end, at), w.conf) for w in c] + rest]
    pieces = [p for c in chunks for p in _split_long(c)]
    # A very short line that the next one would cut off joins it, on its own row: it is often someone else talking.
    joined: list[tuple[list[Word], str]] = []
    for p in pieces:
        text = _text(p)
        if joined and text and p[0].start - joined[-1][0][0].start < 1.0 and len(joined[-1][1]) + len(text) < MAX_CHARS:
            before, shown = joined[-1]
            row = "\n" if _SENTENCE_END.search(before[-1].text) and "\n" not in shown else " "
            joined[-1] = (before + p, (shown + row + text).strip())
        else:
            joined.append((p, text))
    lines: list[Line] = []
    check: list[Line] = []
    repeats = 0
    for p, text in joined:
        if not re.search(r"\w", text):
            continue
        line = Line(p[0].start, p[-1].end, text, sum(w.conf for w in p) / len(p))
        repeats = repeats + 1 if lines and lines[-1].text.lower() == text.lower() else 0
        if line.conf < DROP_BELOW or repeats >= 3 or _STOCK.search(text):
            check.append(Line(line.start, line.end, text + "  (left out)", line.conf))
            continue
        if line.conf < CHECK_BELOW:
            check.append(line)
        lines.append(line)
    for i, line in enumerate(lines):
        end = max(line.end + 0.6, line.start + MIN_SECONDS, line.start + len(line.text) / CHARS_PER_SECOND)
        if i + 1 < len(lines):
            end = min(end, max(lines[i + 1].start, line.start + 0.3))
        line.end = end
    return lines, check


def doubtful_spans(lines: list[Line], seconds: float) -> list[tuple[float, float]]:
    """Stretches worth a second listen: long gaps, and one or two lines alone between gaps.

    With the name hint the model skips some shouted parts and writes things over music. Without it, it does neither
    (tried on SC11, SC01 and SC18), but misspells the names. So the hint is used for the talking, and not here.
    """
    groups: list[list[Line]] = []
    for line in lines:
        if groups and line.start - groups[-1][-1].end < GAP:
            groups[-1].append(line)
        else:
            groups.append([line])
    trusted = [g for g in groups if len(g) > 2]
    edges = [0.0] + [t for g in trusted for t in (g[0].start, g[-1].end)] + [seconds]
    return [(a, b) for a, b in zip(edges[::2], edges[1::2]) if b - a >= GAP]


def cut_wav(src: str, dst: str, span: tuple[float, float]) -> None:
    """Only the stretch span (seconds) of a sound file. Whisper's own -d option still hears past the end of it."""
    with wave.open(src, "rb") as r, wave.open(dst, "wb") as w:
        rate = r.getframerate()
        w.setparams(r.getparams())
        r.setpos(min(r.getnframes(), int(span[0] * rate)))
        w.writeframes(r.readframes(int((span[1] - span[0]) * rate)))


def replace_words(words: list[Word], again: list[Word], span: tuple[float, float]) -> list[Word]:
    """words with everything that starts inside span taken from again."""
    a, b = span[0] - 0.05, span[1] - 0.3
    return sorted([w for w in words if not a <= w.start < b] + [w for w in again if a <= w.start < b], key=lambda w: w.start)


def srt_time(sec: float) -> str:
    ms = max(0, int(round(sec * 1000)))
    return f"{ms // 3_600_000:02d}:{ms // 60_000 % 60:02d}:{ms // 1000 % 60:02d},{ms % 1000:03d}"


def to_srt(lines: Iterable[Line]) -> str:
    return "".join(f"{i}\n{srt_time(l.start)} --> {srt_time(l.end)}\n{l.text}\n\n" for i, l in enumerate(lines, 1))


# --- Files in the player's game folder ------------------------------------------------------------

MADE_FILE = "made_by_nocturne.json"
CHECK_FILE = "lines_to_check.txt"


@dataclass(frozen=True)
class Scene:
    name: str   # SC01_0 for a cutscene, SC01 for a movie
    path: str
    sectors: int
    movie: bool = False

    @property
    def seconds(self) -> float:
        return self.sectors / (150.0 if self.movie else 75.0)

    def write_voices(self, wav: str, stop: Callable[[], bool]) -> None:
        with open(self.path, "rb") as f:
            data = f.read()
        want = self.sectors * (RAW_SECTOR if self.movie else MCF_SECTOR)
        if len(data) != want:
            raise ValueError(f"the file is {len(data)} bytes, expected {want}")
        if self.movie:
            write_wav(wav, decode_movie_sound(data, stop), MOVIE_RATE)
        else:
            write_wav(wav, decode_voices(data, stop), VOICE_RATE)


# Nothing to write down: the five movies have no subtitles on the Japanese discs either, and the opening (SC00) is sung.
SILENT = frozenset(("SC00", "SC08", "SC12", "SC16", "SC17", "SC18"))


def find_scenes(disc_files: str) -> list[Scene]:
    """The movies and real-time cutscenes of the installed game that have speech, each once (several discs list the same file)."""
    out: dict[str, Scene] = {}
    with open(os.path.join(disc_files, "disc_manifest.tsv"), "r", encoding="utf-8") as mf:
        for row in mf:
            cols = row.rstrip("\r\n").split("\t")
            if len(cols) < 8 or cols[0] != "FILE":
                continue
            movie = cols[5] == "RAW2352"
            m = re.fullmatch(r"MOVIE/(SC\d\d)\.STR" if movie else r"MOVIE/(SC\d\d_\d)\.MCF", cols[6].replace("\\", "/").upper())
            if m and m.group(1) not in out and m.group(1) not in SILENT:
                out[m.group(1)] = Scene(m.group(1), os.path.join(disc_files, cols[7]), int(cols[3]), movie)
    return [out[k] for k in sorted(out)]


class Output:
    """subtitles/en/ and the record of which files in it are ours."""

    def __init__(self, subtitles_dir: str) -> None:
        self.root = subtitles_dir
        self.dir = os.path.join(subtitles_dir, "en")
        try:
            with open(os.path.join(self.dir, MADE_FILE), "r", encoding="utf-8") as f:
                made = json.load(f)
            self.made: dict[str, dict] = made if isinstance(made, dict) else {}
        except (OSError, ValueError):
            self.made = {}

    def path(self, scene: str) -> str:
        return os.path.join(self.dir, scene + ".srt")

    def state(self, scene: str) -> str:
        """'own' (the player's file, leave it), 'done' (ours and current) or 'todo'."""
        for own in (os.path.join(self.root, "custom", "en"), os.path.join(self.root, "custom")):
            if os.path.isfile(os.path.join(own, scene + ".srt")):
                return "own"
        if not os.path.isfile(self.path(scene)):
            return "todo"
        rec = self.made.get(scene)
        if not isinstance(rec, dict) or rec.get("sha256") != _sha256(self.path(scene)):
            return "own"
        return "done" if rec.get("version") == MAKER_VERSION else "todo"

    def save(self, scene: str, lines: list[Line], check: list[Line]) -> None:
        os.makedirs(self.dir, exist_ok=True)
        data = to_srt(lines).encode("utf-8")
        _write(self.path(scene), data)
        self.made[scene] = {"version": MAKER_VERSION, "sha256": hashlib.sha256(data).hexdigest(),
                            "check": [[round(l.start, 2), l.text.replace("\n", " ")] for l in check]}
        _write(os.path.join(self.dir, MADE_FILE), json.dumps(self.made, indent=1, sort_keys=True).encode("utf-8"))
        rows = ["Lines the speech tool was unsure about. Fix them in the .srt file of the scene; an edited file is never replaced.\n"]
        for name in sorted(self.made):
            for at, text in self.made[name].get("check", []):
                rows.append(f"{name}  {srt_time(at)[3:8]}  {text}\n")
        _write(os.path.join(self.dir, CHECK_FILE), "".join(rows).encode("utf-8"))


def _write(path: str, data: bytes) -> None:
    tmp = path + ".tmp"
    with open(tmp, "wb") as f:
        f.write(data)
    os.replace(tmp, path)


def _sha256(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while chunk := f.read(1 << 20):
            h.update(chunk)
    return h.hexdigest()


# --- whisper.cpp ----------------------------------------------------------------------------------


def missing_runtime() -> list[str]:
    """Microsoft Visual C++ files whisper.cpp needs and this PC does not have."""
    sysdir = os.path.join(os.environ.get("SystemRoot", r"C:\Windows"), "System32")
    return [d for d in VC_RUNTIME if not os.path.isfile(os.path.join(sysdir, d))]


def fetch(d: Download, folder: str, progress: Callable[[int, int], None], tries: int = 4,
          opener: Callable = urllib.request.urlopen) -> str:
    """Download one pinned file, picking up where a broken download stopped. Returns its path."""
    os.makedirs(folder, exist_ok=True)
    dst = os.path.join(folder, d.file)
    if os.path.isfile(dst):
        if os.path.getsize(dst) == d.size and _sha256(dst) == d.sha256:
            return dst
        os.remove(dst)
    part = dst + ".part"
    error: Exception = OSError("no data")
    for attempt in range(tries):
        have = os.path.getsize(part) if os.path.isfile(part) else 0
        if have > d.size:
            os.remove(part)
            have = 0
        try:
            if have < d.size:
                head = {"User-Agent": "Nocturne"}
                if have:
                    head["Range"] = f"bytes={have}-"
                with opener(urllib.request.Request(d.url, headers=head), timeout=60) as resp:
                    if have and getattr(resp, "status", 200) != 206:
                        have = 0  # the server sent the whole file again
                    with open(part, "ab" if have else "wb") as out:
                        while chunk := resp.read(1 << 18):
                            out.write(chunk)
                            have += len(chunk)
                            if have > d.size:
                                break
                            progress(have, d.size)
            if have == d.size:
                if _sha256(part) == d.sha256:
                    os.replace(part, dst)
                    return dst
                error = ValueError("the file does not match the expected checksum")
                os.remove(part)
            elif have > d.size:
                error = ValueError("the file is larger than expected")
                os.remove(part)
            else:
                error = OSError("the connection closed early")
        except (OSError, urllib.error.URLError) as exc:
            error = exc
        if attempt + 1 < tries:
            time.sleep(2 * (attempt + 1))
    raise RuntimeError(f"could not download {d.name}: {error}")


def unpack_engine(zip_path: str, folder: str) -> None:
    with zipfile.ZipFile(zip_path) as z:
        for info in z.infolist():
            name = info.filename.replace("\\", "/").rsplit("/", 1)[-1]
            if not info.is_dir() and ENGINE_FILES.fullmatch(name):
                with z.open(info) as src, open(os.path.join(folder, name), "wb") as dst:
                    shutil.copyfileobj(src, dst)
    if not os.path.isfile(os.path.join(folder, ENGINE_EXE)):
        raise RuntimeError(f"{ENGINE_EXE} is not in the download")


class Whisper:
    """Runs whisper-cli in its own folder with short relative names: it does not take every letter in a path."""

    def __init__(self, folder: str) -> None:
        self.folder = folder
        self.work = os.path.join(folder, "work")
        self.child: Optional[subprocess.Popen] = None

    def transcribe(self, scene: str, progress: Callable[[float], None], span: Optional[tuple[float, float]] = None) -> dict:
        """The whole scene with the name hint, or only span (seconds) without it. Times count from the start of what it heard."""
        name = scene
        if span:
            name = scene + "_again"
            cut_wav(os.path.join(self.work, scene + ".wav"), os.path.join(self.work, name + ".wav"), span)
        threads = max(1, min(8, (os.cpu_count() or 2) // 2))
        cmd = [os.path.join(self.folder, ENGINE_EXE), "-m", MODEL.file, "-f", f"work/{name}.wav", "-of", f"work/{name}",
               "-ojf", "-l", "en", "-t", str(threads), "-ng", "-nfa", "-dtw", "small.en", "-sns", "-pp"]
        if not span:
            cmd += ["--prompt", NAME_HINT, "--carry-initial-prompt"]
        flags = getattr(subprocess, "BELOW_NORMAL_PRIORITY_CLASS", 0)
        self.child = subprocess.Popen(cmd, cwd=self.folder, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                                      stderr=subprocess.PIPE, text=True, encoding="utf-8", errors="replace",
                                      creationflags=flags)
        tail: list[str] = []
        try:
            assert self.child.stderr is not None
            for row in self.child.stderr:
                m = re.search(r"progress\s*=\s*(\d+)%", row)
                if m:
                    progress(min(1.0, int(m.group(1)) / 100.0))
                elif row.strip():
                    tail = (tail + [row.strip()])[-4:]
            code = self.child.wait()
        finally:
            self.stop()
        if code != 0:
            raise RuntimeError(f"Whisper stopped with code {code & 0xFFFFFFFF:#x}. " + " | ".join(tail))
        with open(os.path.join(self.work, name + ".json"), "r", encoding="utf-8", errors="replace") as f:
            return json.load(f)

    def stop(self) -> None:
        if self.child and self.child.poll() is None:
            self.child.kill()
            self.child.wait()
        self.child = None


def make_all(scenes: list[Scene], out: Output, whisper, log: Callable[[str], None],
             progress: Callable[[str, float, float], None]) -> tuple[int, list[str]]:
    """Make every scene in the list. Returns (made, problems). Each scene is saved as soon as it is done."""
    total = sum(s.seconds for s in scenes) or 1.0
    done = 0.0
    made = 0
    problems: list[str] = []
    shutil.rmtree(whisper.work, ignore_errors=True)
    os.makedirs(whisper.work, exist_ok=True)
    stopping = False

    def voices(s: Scene) -> None:
        s.write_voices(os.path.join(whisper.work, s.name + ".wav"), lambda: stopping)

    # The next scene's voices are read while Whisper works on the current one.
    pool = concurrent.futures.ThreadPoolExecutor(max_workers=1)
    try:
        jobs = {scenes[0].name: pool.submit(voices, scenes[0])} if scenes else {}
        for i, s in enumerate(scenes):
            progress(s.name, done / total, 0.0)
            try:
                job = jobs.pop(s.name)
                job.result()
                if i + 1 < len(scenes):
                    jobs[scenes[i + 1].name] = pool.submit(voices, scenes[i + 1])
                base = done
                doc = whisper.transcribe(s.name, lambda p: progress(s.name, (base + p * s.seconds) / total, p))
                words = words_from_json(doc)
                lines, check = make_lines(words)
                spans = doubtful_spans(lines, s.seconds)
                for span in spans:
                    again = words_from_json(whisper.transcribe(s.name, lambda _p: None, span))
                    words = replace_words(words, [Word(w.text, w.start + span[0], w.end + span[0], w.conf) for w in again], span)
                if spans:
                    lines, check = make_lines(words)
                if out.state(s.name) == "own":
                    raise ValueError("you added your own file meanwhile, so it was left alone")
                out.save(s.name, lines, check)
                made += 1
                # A scene without speech gets an empty file, so it is not tried again every time.
                log(f"  {s.name}: {f'{len(lines)} subtitles' if lines else 'no speech'}" + (f", {len(check)} to check" if check else ""))
            except Exception as exc:  # whatever is wrong with one scene, the others go on
                problems.append(f"{s.name}: {exc}")
                log(f"  {s.name}: {exc}")
                if i + 1 < len(scenes) and scenes[i + 1].name not in jobs:
                    jobs[scenes[i + 1].name] = pool.submit(voices, scenes[i + 1])
            for ext in (".wav", ".json", "_again.wav", "_again.json"):
                try:
                    os.remove(os.path.join(whisper.work, s.name + ext))
                except OSError:
                    pass
            done += s.seconds
        return made, problems
    finally:
        stopping = True
        whisper.stop()
        pool.shutdown(wait=True, cancel_futures=True)
        shutil.rmtree(whisper.work, ignore_errors=True)


def _lock(folder: str):
    """Held while the tool runs, so a second window cannot wipe the first one's work folder. None when taken."""
    os.makedirs(folder, exist_ok=True)
    f = open(os.path.join(folder, "lock"), "a+b")
    try:
        import msvcrt
        f.seek(0)
        msvcrt.locking(f.fileno(), msvcrt.LK_NBLCK, 1)
    except ImportError:
        pass
    except OSError:
        f.close()
        return None
    return f


# --- The window the player sees -------------------------------------------------------------------


def main(argv: Optional[list[str]] = None) -> int:
    ap = argparse.ArgumentParser(description="Make English subtitles for Koudelka's cutscenes and movies on this PC")
    ap.add_argument("--install-dir", default=None, help="Nocturne install folder")
    ap.add_argument("--game-dir", default=None, help="Explicit games/koudelka folder")
    ap.add_argument("--tool-dir", default=None, help="Where Whisper goes (default: tools/portable/whisper)")
    ap.add_argument("--scene", action="append", default=[], help="Only this scene, such as SC08_0 (repeatable)")
    ap.add_argument("--remake", action="store_true", help="Make the files this tool wrote again")
    ap.add_argument("--yes", action="store_true", help="The player already agreed to the download")
    ap.add_argument("--pause", action="store_true", help="Wait for a key before closing")
    args = ap.parse_args(argv)

    import nocturne_ui as ui  # only needed for the interactive run

    def finish(code: int) -> int:
        if args.pause:
            ui.wait_for_keypress("Press any key to close...")
        return code

    def fail(text: str) -> int:
        print(ui.paint(f"  [ERROR] {text}", ui.Style.CRIMSON))
        return finish(1)

    game_dir = args.game_dir or os.path.join(ui.resolve_install_dir(args.install_dir), "games", "koudelka")
    tool_dir = args.tool_dir or os.path.join(os.path.dirname(SCRIPT_DIR), "tools", "portable", "whisper")
    ui.print_banner("KOUDELKA: MAKE SUBTITLES", "Turns the voices on your own discs into English subtitles, on your PC")

    try:
        scenes = find_scenes(os.path.join(game_dir, "disc_files"))
    except OSError:
        return fail(f"Koudelka is not installed at {game_dir}. Build it first.")
    if args.scene:
        wanted = {s.upper() for s in args.scene}
        scenes = [s for s in scenes if s.name in wanted]
    if not scenes:
        return fail("No cutscenes or movies found in your Koudelka install.")

    out = Output(os.path.join(game_dir, "subtitles"))
    states = {s.name: out.state(s.name) for s in scenes}
    own = [n for n, st in states.items() if st == "own"]
    todo = [s for s in scenes if states[s.name] == "todo" or (args.remake and states[s.name] == "done")]
    if own:
        print(f"  Keeping your own files for {len(own)} scene(s): {', '.join(own)}")
    if not todo:
        print("  Every scene already has subtitles. To make one again, delete its .srt file in subtitles/en first.")
        return finish(0)
    if len(todo) + len(own) < len(scenes):
        print(f"  {len(scenes) - len(todo) - len(own)} scene(s) are already made and stay as they are.")

    missing = missing_runtime()
    if missing:
        print("  Whisper needs a small Microsoft package this PC doesn't have yet (Visual C++ Redistributable, x64).")
        print(f"  Install it from {VC_RUNTIME_URL}")
        print("  and start this again. Nothing was downloaded.")
        return finish(1)

    lock = _lock(tool_dir)
    if lock is None:
        return fail("Subtitles are already being made in another window.")
    started = time.monotonic()
    shown = [0.0]

    def bar(label: str, ratio: float, tail: str = "", force: bool = False) -> None:
        now = time.monotonic()
        if now - shown[0] < 0.2 and not force:
            return
        shown[0] = now
        sys.stdout.write(f"\r  {ui.format_bar(ratio)} {ratio * 100:3.0f}%  {label}{tail}\x1b[K")
        sys.stdout.flush()

    def log(text: str) -> None:
        sys.stdout.write("\r\x1b[K" + text + "\n")
        sys.stdout.flush()

    try:
        engine_ok = os.path.isfile(os.path.join(tool_dir, ENGINE.file)) and os.path.isfile(os.path.join(tool_dir, ENGINE_EXE))
        needs = [d for d in (ENGINE, MODEL) if not os.path.isfile(os.path.join(tool_dir, d.file))]
        if needs:
            size = sum(d.size for d in needs)
            if not args.yes:
                print(WHY)
                print(f"  This downloads {size / 1e6:.0f} MB once: " + " and ".join(d.name for d in needs) + ".")
                try:
                    if input("  Download and make subtitles? [y/N]: ").strip().lower() not in ("y", "yes"):
                        print("  Nothing was downloaded.")
                        return finish(ui.EXIT_USER_CANCELLED)
                except EOFError:
                    print("  Nothing was downloaded.")
                    return finish(ui.EXIT_USER_CANCELLED)
            if shutil.disk_usage(tool_dir).free < size + 300_000_000:
                return fail(f"Not enough free space. This needs about {(size + 300_000_000) / 1e6:.0f} MB.")
        ui.print_section("[1/2] Whisper")
        for d in (ENGINE, MODEL):
            fetch(d, tool_dir, lambda n, t, d=d: bar(d.name, n / t, f"  {n / 1e6:.0f} of {t / 1e6:.0f} MB", n == t))
            log(f"  {d.name}: ready")
        if not engine_ok:
            unpack_engine(os.path.join(tool_dir, ENGINE.file), tool_dir)

        minutes = sum(s.seconds for s in todo) / 60.0
        ui.print_section(f"[2/2] Listening to {len(todo)} scenes ({minutes:.0f} minutes of sound)")
        print("  You can close this window at any time. Finished scenes are kept and the rest continue next time.\n")
        started = time.monotonic()

        def progress(scene: str, ratio: float, _inner: float) -> None:
            spent = time.monotonic() - started
            left = f"  about {ui.fmt_time(spent / ratio - spent)} left" if ratio > 0.03 else ""
            bar(scene, ratio, left)

        made, problems = make_all(todo, out, Whisper(tool_dir), log, progress)
    except KeyboardInterrupt:
        log("  Stopped. Finished scenes are kept.")
        return finish(ui.EXIT_USER_CANCELLED)
    except (OSError, RuntimeError, zipfile.BadZipFile) as exc:
        log("")
        return fail(str(exc))
    finally:
        lock.close()

    log("")
    print(f"  Made subtitles for {made} scene(s) in {ui.fmt_time(time.monotonic() - started)}.")
    print(f"  They are in {out.dir}")
    if any(rec.get("check") for rec in out.made.values() if isinstance(rec, dict)):
        print(f"  {CHECK_FILE} in that folder lists the lines Whisper was unsure about.")
    print("  They were made automatically, so expect some mistakes. You can fix any line in the .srt files.")
    print("  Turn them on or off in F1 -> Settings -> Controls -> Subtitles.")
    if problems:
        print(ui.paint(f"  {len(problems)} scene(s) did not work. Start this again to retry them.", ui.Style.CRIMSON))
    return finish(1 if problems else 0)


if __name__ == "__main__":
    sys.exit(main())

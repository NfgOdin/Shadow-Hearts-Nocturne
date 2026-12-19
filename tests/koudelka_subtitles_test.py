#!/usr/bin/env python3
# Written by NFG.
"""Disc-free test for scripts/koudelka_subtitles.py: sound decoding, line making, downloads and which files it may touch.
Every line of text in here is made up."""
from __future__ import annotations

import array
import hashlib
import io
import os
import shutil
import sys
import tempfile
import wave
import zipfile

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(REPO_ROOT, "scripts"))
import koudelka_subtitles as ks  # noqa: E402

FAILURES = 0


def check(label: str, ok: bool) -> None:
    global FAILURES
    print(("[PASS] " if ok else "[FAIL] ") + label)
    if not ok:
        FAILURES += 1


def raises(fn) -> bool:
    try:
        fn()
    except (ValueError, RuntimeError, OSError):
        return True
    return False


def sector(kind: int, channel: int = 0, nibble: int = 0, shift: int = 12) -> bytes:
    buf = bytearray(2048)
    buf[0:3] = bytes([0x60, 1, kind])
    if kind == 4:
        buf[0x20:0x24] = b"strm"
        buf[0x27] = channel
        for b in range(ks.VOICE_BLOCKS):
            o = ks.VOICE_AT + b * 16
            buf[o] = shift
            buf[o + 2:o + 16] = bytes([nibble | nibble << 4]) * 14
        # Junk after the last block must not be read as sound.
        buf[ks.VOICE_AT + ks.VOICE_BLOCKS * 16:] = b"\x77" * (2048 - ks.VOICE_AT - ks.VOICE_BLOCKS * 16)
    return bytes(buf)


def test_sound() -> None:
    got = ks.decode_voices(sector(1) + sector(4, 0, 4, 8) + sector(4, 1, 2, 8) + sector(2))
    check("one sector per channel is 1/15 s", len(got) == 2940 and ks.VOICE_RATE // 15 == 2940)
    check("both channels are mixed", set(got) == {(4 * 16 + 2 * 16) // 2})
    check("negative samples", set(ks.decode_voices(sector(4, 0, 15, 8))) == {-16})
    # Filter 1 with no input: each sample is 60/64 of the last one, rounded.
    st, out = [1000, 0], array.array("h")
    ks._decode_blocks(bytes([0x10]) + bytes(15), 0, 1, st, out)
    check("the filter uses earlier samples", out[0] == (1000 * 60 + 32) >> 6 and out[1] == (out[0] * 60 + 32) >> 6 and st[0] == out[27])
    check("a wrong file is refused", raises(lambda: ks.decode_voices(b"\0" * 2048)))
    check("a file without sound is refused", raises(lambda: ks.decode_voices(sector(1))))


def xa_sector(left: int, right: int, shift: int = 8, coding: int = 1) -> bytes:
    buf = bytearray(2352)
    buf[18], buf[19] = 0x64, coding
    for g in range(18):
        o = 24 + g * 128
        buf[o + 4:o + 12] = bytes([shift]) * 8
        buf[o + 16:o + 128] = bytes([left | right << 4]) * 112
    buf[24 + 18 * 128:] = b"\x77" * (2352 - 24 - 18 * 128)  # junk after the last group
    return bytes(buf)


def test_movie_sound() -> None:
    video = bytearray(2352)
    video[18] = 0x48
    got = ks.decode_movie_sound(bytes(video) * 7 + xa_sector(4, 2))
    check("one movie sound sector is 8 sectors of time", len(got) == 2016 and abs(2016 / ks.MOVIE_RATE - 8 / 150) < 1e-9)
    check("left and right are mixed", set(got) == {(4 * 16 + 2 * 16) // 2})
    check("negative movie samples", set(ks.decode_movie_sound(xa_sector(15, 15))) == {-16})
    check("another sound format is refused", raises(lambda: ks.decode_movie_sound(xa_sector(1, 1, coding=5))))
    check("a movie without sound is refused", raises(lambda: ks.decode_movie_sound(bytes(video))))


def test_cut_wav() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        src, dst = os.path.join(tmp, "a.wav"), os.path.join(tmp, "b.wav")
        ks.write_wav(src, array.array("h", range(1000)), 100)
        ks.cut_wav(src, dst, (2.0, 5.0))
        with wave.open(dst, "rb") as w:
            got = array.array("h", w.readframes(w.getnframes()))
            check("only the asked stretch is heard again", w.getframerate() == 100 and list(got) == list(range(200, 500)))


def doc(*segments: list[tuple[str, float, float]]) -> dict:
    return {"transcription": [
        {"tokens": [{"text": "[_BEG_]", "t_dtw": -1, "p": 1.0}] +
                   [{"text": t, "t_dtw": int(round(at * 100)), "p": p} for t, at, p in seg]} for seg in segments]}


def test_lines() -> None:
    w = ks.words_from_json(doc([(" Good", 6.0, .9), (" mor", 6.5, .9), ("ning", 6.7, .7), (".", 7.0, .9)]))
    check("tokens join into words", [x.text for x in w] == ["Good", "morning."] and w[1].start == 6.5 and w[1].end == 7.0)
    check("word confidence is the average", abs(w[1].conf - (.9 + .7 + .9) / 3) < 1e-6)

    lines, chk = ks.make_lines(ks.words_from_json(doc(
        [(" The", 6.0, .9), (" soup", 6.4, .9), (" is", 6.8, .9), (" cold", 7.2, .9), (".", 7.4, .9)],
        [(" Heat", 9.0, .9), (" it", 9.3, .9), (" up", 9.6, .9), (",", 9.7, .9), (" Mr", 10.0, .9), (".", 10.0, .9), (" Baker", 10.2, .9), (".", 10.5, .9)],
        [(" No", 20.0, .9), (".", 20.2, .9)])))
    check("one subtitle per sentence, starting on its first word",
          [(l.start, l.text) for l in lines] == [(6.0, "The soup is cold."), (9.0, "Heat it up, Mr. Baker."), (20.0, "No.")])
    check("a line does not hang until the next one", lines[1].end < 12.0 and lines[0].end <= 9.0)
    check("a short line stays long enough to read", lines[2].end - lines[2].start >= ks.MIN_SECONDS - 1e-6)
    check("nothing to check when the words are sure", not chk)

    lines, _ = ks.make_lines(ks.words_from_json(doc([(" Why", 1.0, .9), ("?", 1.2, .9), (" Because", 1.6, .9), (".", 3.0, .9)])))
    check("a very short line shares the screen on its own row", [l.text for l in lines] == ["Why?\nBecause."])

    lines, _ = ks.make_lines(ks.words_from_json(doc(
        [(" And", 1.0, .9), (" then", 3.0, .9), (" it", 3.3, .9), (" rained", 3.6, .9), (".", 4.0, .9)],
        [(" The", 10.0, .9), (" whole", 10.3, .9), (" long", 10.6, .9), (" evening", 10.9, .9), (" through", 11.2, .9),
         (" and", 13.0, .9), (" on", 13.3, .9), (".", 13.5, .9)])))
    check("a pause after the first word does not split it off, a later one starts a new line",
          [l.text for l in lines] == ["And then it rained.", "The whole long evening through", "and on."])

    lines, _ = ks.make_lines(ks.words_from_json(doc([(" It's", 1.0, .9), (" raining", 7.0, .9), (".", 7.5, .9)])))
    check("a first word heard far too early moves to its sentence", [(round(l.start, 1), l.text) for l in lines] == [(6.7, "It's raining.")])

    long = [(f" word{i}", 1.0 + i * 0.3, .9) for i in range(40)]
    long[19] = (" comma,", long[19][1], .9)
    lines, _ = ks.make_lines(ks.words_from_json(doc(long)))
    check("long speech is cut to fit", len(lines) > 1 and all(len(l.text) <= ks.MAX_CHARS for l in lines))
    check("no word is lost when cutting", " ".join(l.text for l in lines) == "".join(t for t, _, _ in long).strip())
    check("it cuts at the comma", any(l.text.endswith("comma,") for l in lines))
    check("lines never overlap", all(a.end <= b.start + 1e-6 for a, b in zip(lines, lines[1:])))

    lines, chk = ks.make_lines(ks.words_from_json(doc(
        [(" Sure", 1.0, .9), (".", 1.3, .9)], [(" Maybe", 5.0, .6), (".", 5.3, .6)], [(" Guess", 9.0, .2), (".", 9.3, .2)])))
    check("a guess is left out", [l.text for l in lines] == ["Sure.", "Maybe."])
    check("unsure and left out lines are on the list", len(chk) == 2 and "left out" in chk[1].text)

    lines, _ = ks.make_lines(ks.words_from_json(doc(
        [(" [MUSIC", 1.0, .9), ("]", 1.5, .9)], [(" -", 4.0, .9), (" Hello", 4.1, .9), (".", 4.4, .9)])))
    check("sound notes and dashes are removed", [l.text for l in lines] == ["Hello."])
    lines, _ = ks.make_lines(ks.words_from_json(doc(
        [(" Kadellka", 1.0, .9), (",", 1.2, .9), (" Cadilka", 1.4, .9), (" or", 1.8, .9), (" Kaddelka", 2.0, .9), ("'s", 2.2, .9), (" cod", 2.4, .9), (".", 2.6, .9)])))
    check("her name is spelled right", [l.text for l in lines] == ["Koudelka, Koudelka or Koudelka's cod."])
    note = [(" [", 1.0, .9), ("wind", 1.2, .9), (" howling", 9.0, .9), (" far", 17.0, .9), (" away", 25.0, .9), ("]", 33.0, .9)]
    check("a long sound note alone gives no lines", ks.make_lines(ks.words_from_json(doc(note))) == ([], []))
    lines, _ = ks.make_lines(ks.words_from_json(doc([(" \u266a", 1.0, .9), (" \u266a", 20.0, .9)])))
    check("music signs alone give no lines", lines == [])
    lines, _ = ks.make_lines(ks.words_from_json(doc([(" (", 1.0, .9), ("never", 1.1, .9), (" closed", 1.4, .9), (".", 1.6, .9)])))
    check("a bracket that never closes keeps its words", len(lines) == 1 and "never closed" in lines[0].text)
    lines, _ = ks.make_lines(ks.words_from_json(doc(
        [(" Thanks", 1.0, .9), (" for", 1.2, .9), (" watching", 1.4, .9), ("!", 1.6, .9)],
        [(" Dinner", 5.0, .9), (".", 5.3, .9), ("<|endoftext|>", 5.4, .9), (" <|x|>", 5.5, .9)])))
    check("stock phrases and markers are left out", [l.text for l in lines] == ["Dinner."])

    def at(*starts: float) -> list[ks.Line]:
        return [ks.Line(t, t + 1.0, "x", .9) for t in starts]
    check("gaps and lone lines get a second listen, talk does not",
          ks.doubtful_spans(at(10, 12, 14, 40, 60, 62, 64, 70), 75.0) == [(0.0, 10), (15.0, 60)])
    check("a scene without lines is heard again as a whole", ks.doubtful_spans([], 30.0) == [(0.0, 30.0)])
    check("steady talk is not", ks.doubtful_spans(at(1, 3, 5, 7), 12.0) == [])
    check("misheard spellings of the name", [ks._text([ks.Word(x, 0, 0, 1)]) for x in ("Kudauka!", "Kudaka!", "Kaedelka.")]
          == ["Koudelka!", "Koudelka!", "Koudelka."])
    late = ks.words_from_json(doc([(" that", 8.0, .9), ("?", 19.0, .9)]))
    check("a mark timed far too late does not stretch its word", late[0].text == "that?" and late[0].end == 10.0)
    w1, w2 = [[ks.Word(n, t, t, .9) for n, t in x] for x in ([("a", 5.0), ("bad", 20.0), ("c", 40.0)], [("new", 22.0), ("c", 39.9)])]
    check("the second listen replaces only its own stretch", [w.text for w in ks.replace_words(w1, w2, (6.0, 40.0))] == ["a", "new", "c"])
    same = [[(" Stop", 2.0 * i, .9), (".", 2.0 * i + .3, .9)] for i in range(8)]
    check("a stuck repeat is cut short", len(ks.make_lines(ks.words_from_json(doc(*same)))[0]) == 3)
    back = ks.words_from_json(doc([(" a", 5.0, .9)], [(" b", 4.0, .9)]))
    check("time never runs backwards", back[1].start == 5.0)
    check("no speech gives no lines", ks.make_lines([]) == ([], []))

    check("srt times", ks.srt_time(3661.5) == "01:01:01,500" and ks.srt_time(59.9996) == "00:01:00,000")
    check("srt layout", ks.to_srt([ks.Line(1, 2, "Hi.", 1)]) == "1\n00:00:01,000 --> 00:00:02,000\nHi.\n\n")


class FakeWhisper:
    """Says the name of the scene. Fails for the scenes in bad, and calls hook before answering."""

    def __init__(self, folder: str, bad=(), hook=None, silent=()) -> None:
        self.silent = silent
        self.work = os.path.join(folder, "work")
        self.bad, self.hook, self.asked = bad, hook, []

    def transcribe(self, scene, progress, span=None):
        if span:
            return doc()
        self.asked.append(scene)
        check(f"{scene}: the sound is ready", os.path.isfile(os.path.join(self.work, scene + ".wav")))
        progress(0.5)
        if self.hook:
            self.hook(scene)
        if scene in self.bad:
            raise RuntimeError("stopped")
        if scene in self.silent:
            return doc()
        return doc([(f" {scene}", 1.0, .9), (".", 1.2, .9)], [(" Hm", 5.0, .5), (".", 5.1, .5)])

    def stop(self):
        pass


def test_files(tmp: str) -> None:
    df = os.path.join(tmp, "game", "disc_files")
    os.makedirs(os.path.join(df, "shared"))
    rows = ["# made up", "DISC\t1\tX\tX\t1\t1\tx"]
    data = sector(4, 0, 4, 8) + sector(4, 1, 4, 8)
    for disc in (1, 2):
        for n in (3, 1, 2):
            local = f"shared/SC0{n}_0.MCF"
            with open(os.path.join(df, local), "wb") as f:
                f.write(data)
            rows.append(f"FILE\t{disc}\t0\t2\t{len(data)}\tF1\tMOVIE/SC0{n}_0.MCF\t{local}\tx")
    movie = xa_sector(4, 4)
    with open(os.path.join(df, "shared/SC01.raw"), "wb") as f:
        f.write(movie)
    rows.append("FILE\t1\t0\t1\t2048\tRAW2352\tMOVIE/SC16.STR\tshared/SC01.raw\tx")  # no speech in this one
    rows += ["FILE\t1\t0\t1\t2048\tRAW2352\tMOVIE/SC01.STR\tshared/SC01.raw\tx", "FILE\t1\t0\t1\t2048\tF1\tMOVIE/ENDING.MCF\tx\tx"]
    with open(os.path.join(df, "disc_manifest.tsv"), "w", encoding="utf-8") as f:
        f.write("\n".join(rows) + "\n")
    everything = ks.find_scenes(df)
    check("each scene once, in order, and no ending", [s.name for s in everything] == ["SC01", "SC01_0", "SC02_0", "SC03_0"])
    check("movie length", everything[0].movie and abs(everything[0].seconds - 1 / 150) < 1e-9)
    scenes = everything[1:]
    check("scene length", abs(scenes[0].seconds - 2 / 75) < 1e-9)

    subs = os.path.join(tmp, "game", "subtitles")
    os.makedirs(os.path.join(subs, "custom"))
    with open(os.path.join(subs, "custom", "SC03_0.srt"), "w") as f:
        f.write("mine")
    out = ks.Output(subs)
    check("a custom file means the scene is left out", [out.state(s.name) for s in scenes] == ["todo", "todo", "own"])

    todo = scenes[:2]
    quiet = (lambda *_: None, lambda *_: None)
    w = FakeWhisper(tmp, bad=("SC01_0",))
    made, problems = ks.make_all(todo, out, w, *quiet)
    check("one bad scene does not stop the rest", made == 1 and len(problems) == 1 and w.asked == ["SC01_0", "SC02_0"])
    check("the work folder is gone afterwards", not os.path.exists(w.work))
    out = ks.Output(subs)
    check("a finished scene is remembered", (out.state("SC01_0"), out.state("SC02_0")) == ("todo", "done"))
    ks.make_all(todo[:1], out, FakeWhisper(tmp), *quiet)
    with open(out.path("SC01_0"), encoding="utf-8") as f:
        check("the subtitle is on disk", "SC01_0." in f.read())
    with open(os.path.join(out.dir, ks.CHECK_FILE), encoding="utf-8") as f:
        text = f.read()
    check("the list of lines to check covers every scene", "SC01_0  00:05  Hm." in text and "SC02_0  00:05  Hm." in text)

    with open(out.path("SC01_0"), "a", encoding="utf-8") as f:
        f.write("2\n00:00:09,000 --> 00:00:10,000\nMy own line\n")
    check("an edited file counts as the player's", ks.Output(subs).state("SC01_0") == "own")
    with open(out.path("SC04_0"), "w") as f:
        f.write("placed by hand")
    check("a file we did not make counts as the player's", ks.Output(subs).state("SC04_0") == "own")

    def add_own(scene: str) -> None:
        with open(out.path(scene), "w") as f:
            f.write("added meanwhile")
    os.remove(out.path("SC02_0"))
    out = ks.Output(subs)
    made, problems = ks.make_all([scenes[1]], out, FakeWhisper(tmp, hook=add_own), *quiet)
    with open(out.path("SC02_0")) as f:
        check("a file added while it worked is not replaced", made == 0 and len(problems) == 1 and f.read() == "added meanwhile")

    out = ks.Output(subs)
    made, problems = ks.make_all(everything[:1], out, FakeWhisper(tmp, silent=("SC01",)), *quiet)
    check("a movie without speech is done, with an empty file",
          made == 1 and not problems and os.path.getsize(out.path("SC01")) == 0 and ks.Output(subs).state("SC01") == "done")

    old = out.made["SC01_0"]
    ks.Output(subs)
    out.made["SC05_0"] = dict(old, version=ks.MAKER_VERSION - 1)
    shutil.copyfile(out.path("SC04_0"), out.path("SC05_0"))
    out.made["SC05_0"]["sha256"] = ks._sha256(out.path("SC05_0"))
    check("our file from an older version is made again", out.state("SC05_0") == "todo")

    with open(os.path.join(df, "shared/SC02_0.MCF"), "wb") as f:
        f.write(b"short")
    os.remove(out.path("SC02_0"))
    made, problems = ks.make_all([scenes[1]], ks.Output(subs), FakeWhisper(tmp), *quiet)
    check("a damaged cutscene is reported, not used", made == 0 and "expected" in problems[0])


class FakeServer:
    """Serves body. drop cuts the first answer short, ranges=False ignores Range like some servers do."""

    def __init__(self, body: bytes, drop: int = 0, ranges: bool = True) -> None:
        self.body, self.drop, self.ranges, self.calls = body, drop, ranges, []

    def __call__(self, req, timeout=0):
        rng = req.get_header("Range")
        self.calls.append(rng)
        at = int(rng[6:-1]) if rng and self.ranges else 0
        data = self.body[at:]
        if self.drop:
            data, self.drop = data[:self.drop], 0
        resp = io.BytesIO(data)
        resp.status = 206 if at else 200
        return resp


def test_download(tmp: str) -> None:
    real_sleep, ks.time.sleep = ks.time.sleep, lambda _s: None
    try:
        body = bytes(range(256)) * 40
        d = ks.Download("thing", "https://example.invalid/x", "x.bin", len(body), hashlib.sha256(body).hexdigest())
        for label, ranges in (("a broken download goes on where it stopped", True), ("or starts over when the server cannot", False)):
            folder = os.path.join(tmp, f"dl{ranges}")
            srv = FakeServer(body, drop=1000, ranges=ranges)
            path = ks.fetch(d, folder, lambda *_: None, opener=srv)
            with open(path, "rb") as f:
                check(label, f.read() == body and srv.calls == [None, "bytes=1000-"])
        check("a finished download is not fetched again", ks.fetch(d, folder, lambda *_: None, opener=None) == path)
        with open(path, "wb") as f:
            f.write(b"damaged")
        srv = FakeServer(body)
        ks.fetch(d, folder, lambda *_: None, opener=srv)
        check("a damaged one is", len(srv.calls) == 1)
        bad = os.path.join(tmp, "bad")
        for wrong in (body[:-1] + b"!", body + b"more"):
            check("wrong contents are refused", raises(lambda: ks.fetch(d, bad, lambda *_: None, opener=FakeServer(wrong))))
        check("and not left behind", os.listdir(bad) == [])
    finally:
        ks.time.sleep = real_sleep

    z = os.path.join(tmp, "e.zip")
    with zipfile.ZipFile(z, "w") as f:
        for n in ("Release/whisper-cli.exe", "Release/whisper.dll", "Release/ggml-cpu-sse42.dll", "Release/whisper-server.exe",
                  "../ggml.dll", "Release/SDL2.dll"):
            f.writestr(n, b"x")
    eng = os.path.join(tmp, "eng")
    os.makedirs(eng)
    ks.unpack_engine(z, eng)
    check("only the needed files are unpacked, inside the folder",
          sorted(os.listdir(eng)) == ["ggml-cpu-sse42.dll", "ggml.dll", "whisper-cli.exe", "whisper.dll"]
          and not os.path.exists(os.path.join(tmp, "ggml.dll")))
    check("downloads are pinned", all(len(x.sha256) == 64 and x.url.startswith("https://") for x in (ks.ENGINE, ks.MODEL)))


def main() -> int:
    tmp = tempfile.mkdtemp(prefix="kdl_subs_test_")
    try:
        test_sound()
        test_movie_sound()
        test_cut_wav()
        test_lines()
        test_files(tmp)
        test_download(tmp)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    if FAILURES:
        print(f"koudelka_subtitles_test FAILED ({FAILURES})")
        return 1
    print("koudelka_subtitles_test PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())

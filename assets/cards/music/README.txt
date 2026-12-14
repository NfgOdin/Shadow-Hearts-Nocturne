Shadow Hearts: Nocturne — Custom Card Game Soundtrack & Result Sounds
======================================================================

Drop your own .mp3 or .wav files directly into this folder!

1. Background Music (loops automatically inside the Card Game):
   - bgm.mp3 / bgm.wav          -> Main Card Game BGM
   - Any other .mp3 / .wav      -> Added to the BGM rotation (use '>>' to skip)
   - Optional context prefixes:
       binder_*.mp3 / .wav      -> Plays while browsing the 3-Ring Binder / Deck Builder
       duel_*.mp3 / .wav        -> Plays during normal Judgment Ring Duels
       boss_*.mp3 / .wav        -> Plays during Hard / Boss Duels

2. Game Over / Match Result Sounds (plays once when a duel ends, pausing BGM):
   - win.mp3 / win.wav          -> Played on Victory (or victory.mp3 / victory.wav)
   - lose.mp3 / lose.wav        -> Played on Game Over / Defeat (defeat / gameover also work)
   - draw.mp3 / draw.wav        -> Played on Draw / Stalemate (tie.mp3 / tie.wav also work)

Controls inside the Card Game header:
   - "BGM: ON / OFF" toggles custom music playback.
   - ">>" skips to the next BGM track in this folder.

Bundled tracks (provenance)
---------------------------
win.mp3, lose.mp3 and draw.mp3 are original tracks made by NfgOdin with Suno on a
paid Pro account, which covers redistributing them with Nocturne. Each file's ID3
tags hold its Suno song link. Tracks you drop in here yourself stay local: *.mp3 is
gitignored, so only files added on purpose with `git add -f` ever get committed.

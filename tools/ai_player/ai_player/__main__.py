# Written by NFG.
"""AI Player command line. From the repo root:

    tools\\ai_player\\ai_player.cmd install            copy the built bridge into games\\koudelka
    tools\\ai_player\\ai_player.cmd status             is the game connected?
    tools\\ai_player\\ai_player.cmd watch              room, scene, HP and MP, once a second
    tools\\ai_player\\ai_player.cmd press cross        tap buttons (several are pressed together)
    tools\\ai_player\\ai_player.cmd picture            save what the game shows as a PNG
    tools\\ai_player\\ai_player.cmd board              print the battle board
    tools\\ai_player\\ai_player.cmd battle             fight every battle while you walk around

Every command takes --game-dir (default: games\\koudelka in this repo). See README.md.
"""
from __future__ import annotations

import argparse
import os
import shutil
import sys
import time
from pathlib import Path

from . import png
from .battle import AutoBattle
from .bridge import BUTTONS, Bridge, BridgeClosed, BridgeError, GameNotRunning, PlayerTookOver, Step, tap
from .games import koudelka

MOD_FOLDER = "NFG-AIPlayer"
REPO = Path(__file__).resolve().parents[3]


def _built_mod(build_dir: Path) -> Path:
    return build_dir / "ai_player_game" / "mods" / MOD_FOLDER


def _connect(game_dir: Path) -> Bridge:
    return Bridge(game_dir / "mods" / MOD_FOLDER / "bridge.json")


def install(game_dir: Path, build_dir: Path) -> int:
    src = _built_mod(build_dir)
    dll = src / "plugins" / "ai_bridge.dll"
    meta = src / "mod.json"
    if not dll.is_file():
        # A release install has no build folder: the zip puts the bridge in engine\plugins.
        dll = REPO / "engine" / "plugins" / "ai_bridge.dll"
        meta = Path(__file__).resolve().parents[1] / "mod" / "mod.json"
    if not dll.is_file():
        print(f"No built bridge in {src} or {dll.parent}. Build it first: ninja -C {build_dir} nocturne_ai_bridge")
        return 1
    if not (game_dir / "keys.ini").is_file():
        print(f"{game_dir} doesn't look like a Nocturne game folder (no keys.ini).")
        return 1
    dst = game_dir / "mods" / MOD_FOLDER
    (dst / "plugins").mkdir(parents=True, exist_ok=True)
    shutil.copy2(meta, dst / "mod.json")
    shutil.copy2(dll, dst / "plugins" / "ai_bridge.dll")
    print(f"Installed the bridge to {dst}")
    print("Before it runs:")
    print("  1. Turn on \"AI Player Bridge [BETA]\" in the launcher's Mods page (it starts off).")
    print(f"  2. Set allow_native_plugins = 1 in {game_dir / 'keys.ini'}.")
    print("Achievements pause while it is on. Touch your controller at any time to take over.")
    return 0


def status(game_dir: Path) -> int:
    b = _connect(game_dir)
    try:
        st = b.status()
        print(f"Connected: {b.game}, {b.ram_size // 1024} KB of game memory, lockstep {'on' if b.lockstep else 'off'}")
        print(f"Frame {st['frame']}, buttons the player is holding: {st['player_buttons']}, "
              f"player took over: {st['player_took_over']}")
        if b.game == "koudelka":
            print(koudelka.read_state(b).line())
    finally:
        b.close()
    return 0


def watch(game_dir: Path, seconds: float) -> int:
    b = _connect(game_dir)
    print("Watching. Ctrl+C to stop. This only reads; play as normal.")
    last = ""
    try:
        end = time.monotonic() + seconds if seconds > 0 else None
        while end is None or time.monotonic() < end:
            try:
                line = koudelka.read_state(b).line() if b.game == "koudelka" else f"frame {b.status()['frame']}"
            except GameNotRunning:
                line = "game paused (F1 menu, minimized or not focused)"
            if line != last:
                print(f"{time.strftime('%H:%M:%S')}  {line}", flush=True)
                last = line
            time.sleep(1.0)
    except KeyboardInterrupt:
        pass
    finally:
        b.close()
    return 0


def press(game_dir: Path, buttons: list[str], hold: int, times: int, gap: int) -> int:
    bad = [x for x in buttons if x not in BUTTONS]
    if bad:
        print(f"Unknown button {', '.join(bad)}. Buttons: {', '.join(BUTTONS)}")
        return 2
    b = _connect(game_dir)
    try:
        steps: list[Step] = []
        for _ in range(times):
            steps += tap(*buttons, hold=hold, gap=gap)
        before = koudelka.read_state(b) if b.game == "koudelka" else None
        b.press(steps)
        print(f"Pressed {'+'.join(buttons)} {times}x ({hold} frames down, {gap} up).")
        if before is not None:
            after = koudelka.read_state(b)
            print(f"  before: {before.line()}")
            print(f"  after:  {after.line()}")
    except PlayerTookOver:
        print("You touched the controller, so the program let go. Nothing more was pressed.")
        return 1
    finally:
        b.close()
    return 0


def picture(game_dir: Path, out: Path | None, width: int, height: int) -> int:
    b = _connect(game_dir)
    try:
        if b.game == "koudelka":
            st = koudelka.read_state(b)
            if st.scene not in koudelka.PICTURE_SAFE:
                print(f"Not taking a picture while the game is in scene '{st.scene}' "
                      "(movies and unknown screens are skipped on purpose). Try again in a room or a battle.")
                return 1
        pic = b.picture(width, height)
    finally:
        b.close()
    if out is None:
        folder = Path(os.environ.get("LOCALAPPDATA", Path.home())) / "NocturneAIPlayer" / "pictures"
        folder.mkdir(parents=True, exist_ok=True)
        out = folder / f"{b.game}_{time.strftime('%Y%m%d_%H%M%S')}_f{pic.frame}.png"
    out.write_bytes(png.encode(pic.width, pic.height, pic.rgba))
    print(f"Saved {pic.width}x{pic.height} picture of frame {pic.frame} to {out}")
    return 0


def board(game_dir: Path) -> int:
    b = _connect(game_dir)
    try:
        units = koudelka.read_board(b) if b.game == "koudelka" else []
    finally:
        b.close()
    if not units:
        print("No battle on the board right now.")
        return 1
    print(koudelka.draw_board(units))
    return 0


def battle(game_dir: Path, min_hp: int, battles: int) -> int:
    b = _connect(game_dir)
    if b.game != "koudelka":
        print(f"Auto-battle knows Koudelka only, and this is {b.game}.")
        b.close()
        return 1
    print("Auto-battle [BETA] on. Walk around yourself; it fights each battle that starts: attacks when an enemy is in reach,")
    print(f"otherwise waits. It stops if anyone drops under {min_hp}% HP. Touch the controller in a battle to take it")
    print("over; it picks up again at the next one. Ctrl+C stops it.")
    try:
        res = AutoBattle(b, min_hp=min_hp / 100.0, battles=battles,
                         say=lambda t: print(f"{time.strftime('%H:%M:%S')}  {t}", flush=True)).run()
    finally:
        b.close()
    print(f"Stopped: {res.reason}. {res.battles} battles won, {res.turns} turns, {res.moves} moves, {res.attacks} attacks.")
    return 0


def main(argv: list[str] | None = None) -> int:
    p = argparse.ArgumentParser(prog="ai_player", description="Plays Shadow Hearts: Nocturne games through the local bridge plugin.")
    p.add_argument("--game-dir", type=Path, default=REPO / "games" / "koudelka")
    sub = p.add_subparsers(dest="cmd", required=True)
    pi = sub.add_parser("install", help="copy the built bridge mod into the game folder")
    pi.add_argument("--build-dir", type=Path, default=REPO / "build" / "engine")
    sub.add_parser("status", help="connect to the running game and show what the bridge sees")
    pw = sub.add_parser("watch", help="show room, scene, HP and MP once a second (read only)")
    pw.add_argument("--seconds", type=float, default=0, help="stop after this long (default: until Ctrl+C)")
    pp = sub.add_parser("press", help="tap buttons, e.g. 'press cross' or 'press up --hold 60'")
    pp.add_argument("buttons", nargs="+", choices=list(BUTTONS), metavar="button")
    pp.add_argument("--hold", type=int, default=4, help="frames held down (default 4, max 600)")
    pp.add_argument("--times", type=int, default=1)
    pp.add_argument("--gap", type=int, default=10, help="frames let go between taps (default 10)")
    pc = sub.add_parser("picture", help="save a small PNG of what the game shows")
    pc.add_argument("--out", type=Path)
    pc.add_argument("--width", type=int, default=512)
    pc.add_argument("--height", type=int, default=384)
    sub.add_parser("board", help="[BETA] print the battle board, chess style (Koudelka)")
    pb = sub.add_parser("battle", help="[BETA] fight every battle that starts while you walk around (Koudelka)")
    pb.add_argument("--min-hp", type=int, default=25, help="stop when anyone is under this %% of their HP (default 25)")
    pb.add_argument("--battles", type=int, default=0, help="stop after this many battles (default: no limit)")
    a = p.parse_args(argv)
    try:
        if a.cmd == "install":
            return install(a.game_dir, a.build_dir)
        if a.cmd == "status":
            return status(a.game_dir)
        if a.cmd == "watch":
            return watch(a.game_dir, a.seconds)
        if a.cmd == "board":
            return board(a.game_dir)
        if a.cmd == "battle":
            return battle(a.game_dir, a.min_hp, a.battles)
        if a.cmd == "press":
            return press(a.game_dir, a.buttons, a.hold, a.times, a.gap)
        return picture(a.game_dir, a.out, a.width, a.height)
    except BridgeClosed as e:
        print(e)
        return 1
    except BridgeError as e:
        print(f"The game said: {e}")
        return 1


if __name__ == "__main__":
    sys.exit(main())

# Written by NFG.
"""AI Player command line.

    python -m ai_player install --game-dir <Nocturne>/games/koudelka [--build-dir build/engine]
    python -m ai_player status  --game-dir <Nocturne>/games/koudelka

Run from tools/ai_player. See README.md.
"""
from __future__ import annotations

import argparse
import shutil
import sys
from pathlib import Path

from .bridge import Bridge, BridgeError

MOD_FOLDER = "NFG-AIPlayer"
REPO = Path(__file__).resolve().parents[3]


def _built_mod(build_dir: Path) -> Path:
    return build_dir / "ai_player_game" / "mods" / MOD_FOLDER


def install(game_dir: Path, build_dir: Path) -> int:
    src = _built_mod(build_dir)
    dll = src / "plugins" / "ai_bridge.dll"
    if not dll.is_file():
        print(f"No built bridge at {dll}. Build it first: ninja -C {build_dir} nocturne_ai_bridge")
        return 1
    if not (game_dir / "keys.ini").is_file():
        print(f"{game_dir} doesn't look like a Nocturne game folder (no keys.ini).")
        return 1
    dst = game_dir / "mods" / MOD_FOLDER
    (dst / "plugins").mkdir(parents=True, exist_ok=True)
    shutil.copy2(src / "mod.json", dst / "mod.json")
    shutil.copy2(dll, dst / "plugins" / "ai_bridge.dll")
    print(f"Installed the bridge to {dst}")
    print("Before it runs:")
    print("  1. Turn on \"AI Player Bridge [BETA]\" in the launcher's Mods page (it starts off).")
    print(f"  2. Set allow_native_plugins = 1 in {game_dir / 'keys.ini'}.")
    print("Achievements pause while it is on. Touch your controller at any time to take over.")
    return 0


def status(game_dir: Path) -> int:
    try:
        b = Bridge(game_dir / "mods" / MOD_FOLDER / "bridge.json")
    except BridgeError as e:
        print(e)
        return 1
    try:
        st = b.status()
        print(f"Connected: {b.game}, {b.ram_size // 1024} KB of game memory, lockstep {'on' if b.lockstep else 'off'}")
        print(f"Frame {st['frame']}, buttons the player is holding: {st['player_buttons']}, "
              f"player took over: {st['player_took_over']}")
    except BridgeError as e:
        print(e)
        return 1
    finally:
        b.close()
    return 0


def main(argv: list[str] | None = None) -> int:
    p = argparse.ArgumentParser(prog="ai_player", description="Plays Shadow Hearts: Nocturne games through the local bridge plugin.")
    sub = p.add_subparsers(dest="cmd", required=True)
    pi = sub.add_parser("install", help="copy the built bridge mod into a game folder")
    pi.add_argument("--game-dir", type=Path, required=True)
    pi.add_argument("--build-dir", type=Path, default=REPO / "build" / "engine")
    ps = sub.add_parser("status", help="connect to a running game and show what the bridge sees")
    ps.add_argument("--game-dir", type=Path, required=True)
    a = p.parse_args(argv)
    if a.cmd == "install":
        return install(a.game_dir, a.build_dir)
    return status(a.game_dir)


if __name__ == "__main__":
    sys.exit(main())

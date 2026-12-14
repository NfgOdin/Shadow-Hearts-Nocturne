# Written by NFG.
"""Client for the bridge plugin (tools/ai_player/bridge/ai_bridge.cpp). The protocol is in the README."""
from __future__ import annotations

import json
import socket
import struct
from dataclasses import dataclass
from pathlib import Path

BUTTONS = {
    "cross": 1 << 0, "circle": 1 << 1, "square": 1 << 2, "triangle": 1 << 3,
    "l1": 1 << 4, "r1": 1 << 5, "l2": 1 << 6, "r2": 1 << 7,
    "select": 1 << 8, "start": 1 << 9, "up": 1 << 10, "down": 1 << 11, "left": 1 << 12, "right": 1 << 13,
}
MAX_STEP_FRAMES = 600
MAX_STEPS = 64


class BridgeError(RuntimeError):
    """The bridge refused a request."""


class GameNotRunning(BridgeError):
    """The game isn't running frames right now: paused, menu open or minimized."""


class PlayerTookOver(BridgeError):
    """Someone touched the real controller or keyboard."""


class BridgeClosed(BridgeError):
    """The game closed or the mod was turned off."""


@dataclass(frozen=True)
class Step:
    """Buttons held together for a number of game frames. No buttons means a pause."""
    buttons: tuple[str, ...] = ()
    frames: int = 1

    def wire(self) -> str:
        mask = 0
        for name in self.buttons:
            mask |= BUTTONS[name]
        if not 1 <= self.frames <= MAX_STEP_FRAMES:
            raise ValueError(f"a step lasts 1 to {MAX_STEP_FRAMES} frames, not {self.frames}")
        return f"{mask} 128 128 128 128 {self.frames}"


@dataclass(frozen=True)
class Picture:
    width: int
    height: int
    rgba: bytes
    frame: int


def tap(*buttons: str, hold: int = 4, gap: int = 10) -> list[Step]:
    """A normal button press: down for a moment, then let go long enough for the game to see it."""
    return [Step(buttons, hold), Step((), gap)]


class Bridge:
    def __init__(self, info_file: Path, timeout: float = 70.0):
        try:
            info = json.loads(Path(info_file).read_text(encoding="utf-8"))
            self._sock = socket.create_connection(("127.0.0.1", int(info["port"])), timeout=5)
        except FileNotFoundError:
            raise BridgeClosed(f"{info_file} is missing. Is the game running with the NFG-AIPlayer mod on?") from None
        except OSError as e:
            raise BridgeClosed(f"can't reach the game ({e}). Is it still running?") from None
        self._sock.settimeout(timeout)
        self._file = self._sock.makefile("rb")
        hello, _ = self._ask(f"hello {info['token']}")
        if hello.get("protocol") != 1:
            raise BridgeError("the bridge plugin and this program are from different versions. Run setup again.")
        self.game: str = hello["game"]
        self.ram_size: int = hello["ram_size"]
        self.lockstep: bool = hello["lockstep"]

    def _ask(self, line: str) -> tuple[dict, bytes]:
        try:
            self._sock.sendall(line.encode("ascii") + b"\n")
            head = self._file.readline()
            if not head:
                raise BridgeClosed("the game closed the connection")
            reply = json.loads(head)
            size = int(reply.get("bytes", 0))
            body = self._file.read(size) if size else b""
            if len(body) != size:
                raise BridgeClosed("the game closed the connection")
        except (OSError, ValueError) as e:
            raise BridgeClosed(f"lost the game: {e}") from None
        if not reply.get("ok"):
            why = reply.get("error", "unknown error")
            kind = PlayerTookOver if "took over" in why else GameNotRunning if "not running frames" in why else BridgeError
            raise kind(why)
        return reply, body

    def status(self) -> dict:
        return self._ask("status")[0]

    def read(self, *areas: tuple[int, int]) -> list[bytes]:
        """Reads several (address, length) areas from the same game frame."""
        _, body = self._ask("read " + " ".join(f"{a} {n}" for a, n in areas))
        out, at = [], 0
        for _, n in areas:
            out.append(body[at:at + n])
            at += n
        return out

    def press(self, steps: list[Step], wait: bool = True) -> None:
        """Plays the steps in order. With wait, returns when the last one ended."""
        for i in range(0, len(steps), MAX_STEPS):
            self._ask("pad " + ",".join(s.wire() for s in steps[i:i + MAX_STEPS]))
            if wait or i + MAX_STEPS < len(steps):
                if self._ask("wait")[0].get("player_took_over"):
                    raise PlayerTookOver("player took over")

    def release(self) -> None:
        self._ask("release")

    def resume(self) -> None:
        self._ask("resume")

    def picture(self, width: int = 512, height: int = 384) -> Picture:
        head, body = self._ask(f"picture {width} {height}")
        return Picture(head["width"], head["height"], body, head["picture_frame"])

    def close(self) -> None:
        self._file.close()
        self._sock.close()


def u32(data: bytes, at: int = 0) -> int:
    return struct.unpack_from("<I", data, at)[0]


def u16(data: bytes, at: int = 0) -> int:
    return struct.unpack_from("<H", data, at)[0]

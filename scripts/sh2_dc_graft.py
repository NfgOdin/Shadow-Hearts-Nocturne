#!/usr/bin/env python3
# Written by NFG.
"""Put Director's Cut scenes into the US scripts of maps both versions share.

The US localisation changed these map scripts, so the DC script cannot just replace the US one: the US logic around the
scene has to stay. Instead the scene's block of DC code is copied into the US script:

- Both scripts are walked into instructions and compared as normalised token streams (`difflib`). A DC block the US
  lacks shows up as a "delete" hunk; the US instruction the diff pairs with the first DC instruction after it is where the
  block runs (X).
- At X, whole US instructions (at least 3 bytes, ending on a statement boundary) are replaced by `jmp detour`. The detour,
  appended to the code segment, holds the DC block, then the overwritten US instructions ("replay"), then `jmp` back.
  Detours run in the caller's frame, so its locals stay valid.
- Inside the copied block every operand is moved to the US script: jumps inside the block stay inside it, a jump to the
  block's end goes to the replay, other jumps use the DC to US instruction pairing, called functions use the US function
  the call sites pair with (or a copy of the DC function), static variables use paired operands, and strings are added
  to the US data segment (official US text where the diff pairs the line, else the caller's translation).

Script format (measured on the release scripts): header u8 section count at +1,
u16 directory/code/data units (16 bytes each) at +6/+8/+10, u16 bss/start/end at +0x0c/+0x0e/+0x10, u16 relocation unit
at +0x18. EVNT sections list (u32 id, u16, u16 function) per event. A function starts with 2 bytes of frame info.
The VM evaluates pushes until a statement (0x90-0x9f) or op 0x01 and then empties its operand stack, so a detour may only
jump back on such a boundary. The code segment's zero tail holds static variables (op 0x16 addresses into it), so code
is only ever appended after the whole segment. A copied DC function whose static lives in the DC's tail gets its own
copy of that tail, as long as no DC function that runs as US code uses the same static.
"""
from __future__ import annotations

import difflib
import re
import struct
from typing import Callable, Dict, List, Optional, Set, Tuple

JUMPS = (0x90, 0x91, 0x92)
EVNT = 0x544E5645  # "EVNT"

# Pieces of a line that copied DC helpers build at run time, so a translator never sees the whole sentence. The
# item-received helper puts the item's icon and name first, then one of these endings.
FIXED_TEXT: Dict[bytes, bytes] = {
    "を手に入れた。".encode("cp932"): b" obtained.",
    "の紋章を手に入れた。".encode("cp932"): b" obtained.",
    "のカードを手に入れた。".encode("cp932"): b" obtained.",
}


def _u16(b, o: int) -> int:
    return struct.unpack_from("<H", b, o)[0]


def switch_entries(code, table: int) -> Tuple[List[Tuple[int, int]], int, bool]:
    """Targets of a 0x94 switch table at `table`: [(byte offset of the u16 target, target)], end of table, has default."""
    head = _u16(code, table)
    key_size = {2: 4, 1: 2}.get((head >> 12) & 7, 1)
    p = table + 2
    out = []
    for _ in range(head & 0xFFF):
        p += key_size
        out.append((p, _u16(code, p)))
        p += 2
    has_default = bool(head & 0x8000)
    if has_default:
        out.append((p, _u16(code, p)))
        p += 2
    return out, p, has_default


class Script:
    """A field script: header, events, code and data segments, and every instruction reachable from its entries."""

    def __init__(self, raw: bytes) -> None:
        self.raw = bytes(raw)
        self.sections = raw[1]
        self.dir_units, self.code_units, self.data_units = struct.unpack_from("<HHH", raw, 6)
        self.bss, self.start, self.end = struct.unpack_from("<HHH", raw, 0x0C)
        self.reloc_unit = _u16(raw, 0x18)
        self.code0 = (self.sections + self.dir_units) * 16
        self.data0 = self.code0 + self.code_units * 16
        if self.data0 + self.data_units * 16 > len(raw):
            raise ValueError("script is shorter than its header says")
        self.code = bytes(raw[self.code0 : self.data0])
        self.data = bytes(raw[self.data0 : self.data0 + self.data_units * 16])
        self.events: List[Tuple[int, int, int]] = []  # (kind, id, function)
        for p, kind, table, count, _units in self._event_sections():
            for i in range(count):
                q = p + table + 8 * i
                self.events.append((kind, struct.unpack_from("<I", raw, q)[0], _u16(raw, q + 6)))
        self.insns: Dict[int, Tuple[int, int]] = {}  # ip -> (opcode, length)
        self._walk()

    def _event_sections(self, head=None):
        """(offset, kind, table offset, count, 16-byte units) of each event list, in `head` when it is an edited copy."""
        raw = self.raw if head is None else head
        p = self.sections * 16
        end = p + _u16(raw, 6) * 16
        while p < end:
            magic, table, units, kind, count = struct.unpack_from("<IHHHH", raw, p)
            if magic == EVNT:
                yield p, kind, table, count, units
            if units == 0:
                break
            p += units * 16

    def entries(self) -> List[int]:
        out = [self.start]
        if self.end != 0xFFFF:
            out.append(self.end)
        out += [f for _, _, f in self.events]
        return out

    def _walk(self) -> None:
        code = self.code
        todo = set(self.entries())
        done: Set[int] = set()
        visited: Set[int] = set()
        while todo - done:
            f = min(todo - done)
            done.add(f)
            paths = [f + 2]  # 2 bytes of frame info before the first instruction
            while paths:
                ip = paths.pop()
                last_const = 0
                while ip not in visited and ip < len(code):
                    visited.add(ip)
                    at = ip
                    op = code[ip]
                    ln = 1
                    stop = False
                    if op >= 0xA0:  # built-in or native call: [function byte] argument count
                        ln = 3 if op > 0xBB else 2
                    elif op >= 0x90:  # statements
                        if op in JUMPS:
                            paths.append(_u16(code, ip + 1))
                            ln = 3
                            stop = op == 0x90
                        elif op == 0x94:
                            entries, table_end, has_default = switch_entries(code, _u16(code, ip + 1))
                            paths += [t for _, t in entries]
                            ln = 3
                            if has_default:
                                stop = True
                            else:  # the table sits right after the instruction; execution goes on past it
                                self.insns[at] = (op, ln)
                                ip = table_end
                                continue
                        elif op in (0x98, 0x99):
                            stop = True
                    elif op >= 0x20:
                        if op == 0x8D:
                            ln = 3
                        elif op == 0x8C:  # inline block whose size is the constant pushed before it
                            ln = 1 + min(last_const, 0x1000)
                        elif op == 0x8B:
                            ln = 2
                        elif 0x80 <= op <= 0x89 or 0x60 <= op <= 0x63:
                            ln = 3 if (code[ip + 1] & 0xC0) == 0xC0 else 2
                    else:
                        if op == 0x00:
                            stop = True
                        elif op in (0x0A, 0x0B):
                            ln = 2
                            last_const = code[ip + 1]
                        elif op in (0x0C, 0x0D):
                            ln = 3
                            last_const = _u16(code, ip + 1)
                        elif op in (0x0E, 0x0F):
                            ln = 5
                            last_const = struct.unpack_from("<I", code, ip + 1)[0]
                        elif 0x10 <= op <= 0x13 or op == 0x19:
                            ln = 2
                        elif op in (0x14, 0x15, 0x16, 0x18, 0x1A):
                            ln = 3
                        elif op == 0x1B:  # call script function: u16 address, u8 argument count
                            todo.add(_u16(code, ip + 1))
                            ln = 4
                    self.insns[at] = (op, ln)
                    ip += ln
                    if stop:
                        break

    def cstr(self, off: int) -> bytes:
        end = self.data.find(b"\x00", off)
        return bytes(self.data[off : end if end >= 0 else len(self.data)])

    def call_targets(self) -> List[int]:
        return sorted(
            set(self.entries()) | {_u16(self.code, ip + 1) for ip, (op, _) in self.insns.items() if op == 0x1B}
        )


# ---------------------------------------------------------------------------- normalised comparison

def _token(s: Script, ip: int) -> str:
    op, ln = s.insns[ip]
    if op == 0x15:
        text = s.cstr(_u16(s.code, ip + 1))
        if text.startswith(b"%t0%p4"):
            return "str:plate"
        if text.endswith(b"\n") or b"%d" in text:
            return "str:debug"
        if re.fullmatch(rb"[A-Za-z0-9_]{1,24}", text or b"-") and (re.search(rb"[0-9_]", text) or text.isupper()):
            return "str:" + text.decode()
        if re.fullmatch(rb"(%[st0-9p]*)+", text or b"-"):
            return "str:" + text.decode()
        return "str:text"
    if op == 0x1B:
        return "call/%d" % s.code[ip + 3]
    if op in JUMPS:
        return "jump%02x" % op
    if op == 0x94:
        return "switch"
    if op in (0x16, 0x18, 0x1A):
        return "addr%02x" % op
    const = _const(s.code, ip, op)
    if const is not None:  # one value, several encodings
        return "push %d" % const
    return s.code[ip : ip + ln].hex()


def _const(code, ip: int, op: int) -> Optional[int]:
    if 0x05 <= op <= 0x09:
        return {5: -1, 6: 0, 7: 1, 8: 2, 9: 4}[op]
    if op in (0x0A, 0x0B):
        return code[ip + 1] if op == 0x0A else -code[ip + 1]
    if op in (0x0C, 0x0D):
        return _u16(code, ip + 1) if op == 0x0C else -_u16(code, ip + 1)
    if op == 0x0E:
        return struct.unpack_from("<I", code, ip + 1)[0]
    return None


def function_order(s: Script) -> List[int]:
    """Entries first (start, end, events by kind and id), then called functions in the order they are first called."""
    events = [f for _, _, f in sorted(s.events, key=lambda e: (e[0], e[1]))]
    queue = [s.start] + ([s.end] if s.end != 0xFFFF else []) + events
    bounds = s.call_targets()
    seen: Set[int] = set()
    out: List[int] = []
    i = 0
    while i < len(queue):
        f = queue[i]
        i += 1
        if f in seen:
            continue
        seen.add(f)
        out.append(f)
        hi = min([b for b in bounds if b > f] + [len(s.code)])
        for ip in sorted(x for x in s.insns if f <= x < hi):
            if s.insns[ip][0] == 0x1B:
                queue.append(_u16(s.code, ip + 1))
    return out


def token_stream(s: Script) -> List[Tuple[int, str]]:
    """(ip, token) for every instruction, function by function, without debug printf pairs."""
    bounds = s.call_targets()
    out: List[Tuple[int, str]] = []
    for f in function_order(s):
        hi = min([b for b in bounds if b > f] + [len(s.code)])
        seq: List[Tuple[int, str]] = []
        for ip in sorted(x for x in s.insns if f <= x < hi):
            tok = _token(s, ip)
            if tok.startswith("af") and seq and seq[-1][1] == "str:debug":  # 0xaf dprintf with its format string
                seq.pop()
                continue
            seq.append((ip, tok))
        out += [(ip, t) for ip, t in seq if t != "str:debug"]
    return out


# ---------------------------------------------------------------------------- graft

class GraftError(ValueError):
    pass


class Graft:
    """Copy DC blocks into a US script. `text(jp_bytes) -> ascii_bytes` turns a DC line into the US font's text."""

    def __init__(self, dc_raw: bytes, us_raw: bytes, text: Callable[[bytes], bytes]) -> None:
        self.d = d = Script(dc_raw)
        self.u = u = Script(us_raw)
        if u.reloc_unit or d.reloc_unit:
            raise GraftError("scripts with a relocation table are not supported")
        self.text = text
        self.A = token_stream(d)
        self.B = token_stream(u)
        self.ops = difflib.SequenceMatcher(None, [t for _, t in self.A], [t for _, t in self.B], autojunk=False).get_opcodes()
        self.pair: Dict[int, int] = {}  # DC ip -> US ip
        self.pair_back: Dict[int, int] = {}
        calls: Dict[int, Set[int]] = {}
        statics: Dict[int, Set[int]] = {}
        self.us_text: Dict[bytes, bytes] = {}
        for tag, i1, i2, j1, j2 in self.ops:
            if tag != "equal":
                continue
            for (da, _), (ua, _) in zip(self.A[i1:i2], self.B[j1:j2]):
                self.pair[da] = ua
                self.pair_back[ua] = da
                od, ou = d.code[da], u.code[ua]
                if od == ou and od in (0x1B, 0x16):
                    calls.setdefault(_u16(d.code, da + 1), set()).add(_u16(u.code, ua + 1))
                if od == ou == 0x18:
                    statics.setdefault(_u16(d.code, da + 1), set()).add(_u16(u.code, ua + 1))
                if od == ou == 0x15:  # the same line in both: the DC's Japanese gets the official US English
                    jp, en = d.cstr(_u16(d.code, da + 1)), u.cstr(_u16(u.code, ua + 1))
                    if any(c >= 0x80 for c in jp) and not any(c >= 0x80 for c in en):
                        self.us_text.setdefault(jp, en)
        self.func_map = {k: next(iter(v)) for k, v in calls.items() if len(v) == 1}
        self.static_map = {k: next(iter(v)) for k, v in statics.items() if len(v) == 1}
        self._map_functions_by_body()
        self.dc_bounds = d.call_targets()
        # Static variables past the DC's last instruction, and the DC instructions that use each one.
        self.dc_tail = max(
            switch_entries(d.code, _u16(d.code, ip + 1))[1] if op == 0x94 else ip + ln for ip, (op, ln) in d.insns.items()
        )
        self.tail_users: Dict[int, Set[int]] = {}
        for ip, (op, _) in d.insns.items():
            t = _u16(d.code, ip + 1) if op == 0x16 else -1
            if self.dc_tail <= t < len(d.code):
                self.tail_users.setdefault(t, set()).add(ip)
        self.tail_at: Optional[int] = None
        self.code = bytearray(u.code)
        self.data = bytearray(u.data)
        self.copied: Dict[int, int] = {}
        self.strings: Dict[bytes, int] = {}
        self.hunks: List[Dict[str, int]] = []
        self.new_events: List[Tuple[int, int, int]] = []
        self.replaced_events: List[Tuple[int, int, int]] = []
        self.log: List[str] = []

    def _map_functions_by_body(self) -> None:
        """A DC function no paired call names maps to the one US function with the same body (callees ignored)."""
        def body(s: Script, f: int) -> Tuple[str, ...]:
            hi = min([b for b in s.call_targets() if b > f] + [len(s.code)])
            return tuple("call" if _token(s, ip).startswith("call/") else _token(s, ip)
                         for ip in sorted(x for x in s.insns if f <= x < hi))
        us_bodies: Dict[Tuple[str, ...], List[int]] = {}
        for f in function_order(self.u):
            us_bodies.setdefault(body(self.u, f), []).append(f)
        for f in function_order(self.d):
            if f in self.func_map:
                continue
            b = body(self.d, f)
            if len(b) > 2 and len(us_bodies.get(b, [])) == 1:
                self.func_map[f] = us_bodies[b][0]

    # ---- strings and code space
    def _string(self, dc_off: int) -> int:
        raw = self.d.cstr(dc_off)
        if raw not in self.strings:
            if any(c >= 0x80 for c in raw):
                # Menu choices start with full-width spaces where the US font uses two spaces each; a translation
                # comes back trimmed, so put the indent back. A line of only such spaces is not translated at all.
                pad = 0
                while raw[pad : pad + 2] == b"\x81\x40":
                    pad += 2
                out = self.us_text.get(raw, FIXED_TEXT.get(raw))
                if out is None and pad == len(raw):
                    out = b"  " * (pad // 2)
                elif out is None:
                    out = self.text(raw)
                    if pad:
                        out = b"  " * (pad // 2) + out.lstrip(b" ")
            else:
                out = raw
            self.strings[raw] = len(self.data)
            self.data += out + b"\x00"
            if len(self.data) >= 0x10000:
                raise GraftError("data segment would pass 64 KiB")
        return self.strings[raw]

    def _alloc(self, size: int, align: int = 1) -> int:
        while len(self.code) % align:
            self.code.append(0)
        at = len(self.code)
        self.code += bytes(size)
        return at

    def _function_end(self, f: int) -> int:
        later = [b for b in self.dc_bounds if b > f]
        return later[0] if later else self.dc_tail

    def function(self, f: int) -> int:
        """US address to call for DC function `f`: its paired US function, or a copy of the DC one."""
        if f in self.func_map:
            return self.func_map[f]
        if f in self.copied:
            return self.copied[f]
        lo, hi = f, self._function_end(f)
        at = self._alloc(hi - lo, 2)
        self.copied[f] = at
        self.log.append("copied DC function %#x (%d bytes) to %#x" % (f, hi - lo, at))

        def outside(t: int) -> int:
            raise GraftError("DC function %#x jumps outside itself to %#x" % (f, t))

        # Functions are copied whole, frame header included; only the instructions get relocated.
        self.code[at : at + (hi - lo)] = self.d.code[lo:hi]
        self._relocate(lo, hi, at, outside)
        return at

    def _static(self, t: int) -> int:
        """US address for the DC static variable at `t` (in the DC code segment's tail). Only copied DC code may use
        it: the first use appends a copy of the DC tail, start values included, at the same 16-byte alignment."""
        shared = sorted(ip for ip in self.tail_users.get(t, ()) if ip in self.pair)
        if shared:
            raise GraftError("DC static %#x is also used at DC %#x, which runs as US code" % (t, shared[0]))
        start = self.dc_tail & ~15
        if self.tail_at is None:
            self.tail_at = self._alloc(len(self.d.code) - start, 16)
            self.code[self.tail_at + self.dc_tail - start : self.tail_at + len(self.d.code) - start] = (
                self.d.code[self.dc_tail :]
            )
            self.log.append("copied the DC static variables %#x-%#x to %#x" % (start, len(self.d.code), self.tail_at))
        return self.tail_at + t - start

    def _relocate(self, lo: int, hi: int, at: int, outside: Callable[[int], int]) -> None:
        """Copy DC instructions [lo, hi) to US code at `at` with every operand moved to the US script."""
        d = self.d
        body = bytearray(d.code[lo:hi])

        def target(t: int) -> int:
            return at + (t - lo) if lo <= t < hi else outside(t)

        for ip in sorted(i for i in d.insns if lo <= i < hi):
            op, ln = d.insns[ip]
            r = ip - lo
            if ip + ln > hi:
                raise GraftError("instruction at DC %#x crosses the end of the copied range" % ip)
            if op in JUMPS:
                struct.pack_into("<H", body, r + 1, target(_u16(d.code, ip + 1)))
            elif op == 0x1B:
                struct.pack_into("<H", body, r + 1, self.function(_u16(d.code, ip + 1)))
            elif op == 0x16:  # a function, a label, or a static variable in the code segment
                t = _u16(d.code, ip + 1)
                if t in self.func_map:
                    v = self.func_map[t]
                elif t in self.dc_bounds:
                    v = self.function(t)
                elif self.dc_tail <= t < len(d.code):
                    v = self._static(t)
                elif lo <= t < hi:
                    v = target(t)
                else:
                    raise GraftError("code address %#x at DC %#x has no US partner" % (t, ip))
                struct.pack_into("<H", body, r + 1, v)
            elif op == 0x15:
                struct.pack_into("<H", body, r + 1, self._string(_u16(d.code, ip + 1)))
            elif op == 0x18:
                t = _u16(d.code, ip + 1)
                if t not in self.static_map:
                    raise GraftError("static operand %#x at DC %#x has no US partner" % (t, ip))
                struct.pack_into("<H", body, r + 1, self.static_map[t])
            elif op == 0x94:
                table = _u16(d.code, ip + 1)
                if not lo <= table < hi:
                    raise GraftError("switch table outside the copied range at DC %#x" % ip)
                struct.pack_into("<H", body, r + 1, at + table - lo)
                for p, t in switch_entries(d.code, table)[0]:
                    struct.pack_into("<H", body, p - lo, target(t))
            elif op == 0x8D:
                raise GraftError("op 0x8d in copied code at DC %#x" % ip)
        self.code[at : at + len(body)] = body

    # ---- what to graft
    def _hunk(self, dc_lo: int):
        for tag, i1, i2, j1, j2 in self.ops:
            if tag in ("delete", "replace") and self.A[i1][0] == dc_lo:
                return tag, i1, i2, j1, j2
        raise GraftError("no DC-only block starts at DC %#x" % dc_lo)

    def add_block(self, dc_lo: int) -> None:
        """Run the DC block that starts at `dc_lo` where the DC runs it (before the paired US instruction, or instead of
        the US instructions the diff replaces)."""
        tag, i1, i2, j1, j2 = self._hunk(dc_lo)
        last = self.A[i2 - 1][0]
        hi = last + self.d.insns[last][1]
        if i2 >= len(self.A) or self.A[i2][0] != hi or j2 >= len(self.B):
            raise GraftError("block DC %#x-%#x is not followed by a paired instruction" % (dc_lo, hi))
        x, y = self.B[j1][0], self.B[j2][0]
        if self.pair.get(hi) != y:
            raise GraftError("block DC %#x-%#x: its end does not pair with US %#x" % (dc_lo, hi, y))
        self.hunks.append({"lo": dc_lo, "hi": hi, "x": x, "y": y})
        self.log.append("%s block DC %#x-%#x at US %#x-%#x" % (tag, dc_lo, hi, x, y))

    def add_event(self, kind: int, eid: int) -> None:
        f = [fn for k, i, fn in self.d.events if (k, i) == (kind, eid)]
        if not f:
            raise GraftError("the DC has no event %d/%d" % (kind, eid))
        if any((k, i) == (kind, eid) for k, i, _ in self.u.events):
            raise GraftError("the US already has event %d/%d" % (kind, eid))
        self.new_events.append((kind, eid, f[0]))

    def replace_event(self, kind: int, eid: int) -> None:
        f = [fn for k, i, fn in self.d.events if (k, i) == (kind, eid)]
        if not f or not any((k, i) == (kind, eid) for k, i, _ in self.u.events):
            raise GraftError("event %d/%d is missing in one of the scripts" % (kind, eid))
        self.replaced_events.append((kind, eid, f[0]))

    # ---- build
    def _patch_end(self, x: int, y: int) -> int:
        """End of the US bytes the detour jump overwrites: whole instructions from x, at least 3 bytes, reaching y, and
        ending right after a statement or on an op 0x01 so the VM's operand stack is empty there."""
        u = self.u
        end = x
        last = None
        while not (end - x >= 3 and end >= y and ((last is not None and 0x90 <= last <= 0x9F) or u.code[end] == 0x01)):
            if end not in u.insns:
                raise GraftError("US code at %#x is not a reachable instruction" % end)
            last = u.code[end]
            end += u.insns[end][1]
        return end

    def build(self) -> bytes:
        u = self.u
        for h in self.hunks:
            h["end"] = self._patch_end(h["x"], h["y"])
            h["at"] = self._alloc(h["hi"] - h["lo"])
            h["replay"] = self._alloc(h["end"] - h["y"])
            h["back"] = self._alloc(3)
        by_end = {h["hi"]: h for h in self.hunks}

        def outside(t: int) -> int:
            for h in self.hunks:
                if h["lo"] <= t < h["hi"]:
                    return h["at"] + t - h["lo"]
            if t in by_end:
                return by_end[t]["replay"]
            if t not in self.pair:
                raise GraftError("DC jump target %#x has no US partner" % t)
            return self.pair[t]

        for h in self.hunks:
            self._relocate(h["lo"], h["hi"], h["at"], outside)
            replay = bytearray(u.code[h["y"] : h["end"]])
            for ip in sorted(i for i in u.insns if h["y"] <= i < h["end"]):
                op = u.code[ip]
                if op in JUMPS or op == 0x16:
                    t = _u16(u.code, ip + 1)
                    if h["x"] <= t < h["y"]:
                        raise GraftError("replayed US jump at %#x goes into the replaced range" % ip)
                    if h["y"] <= t < h["end"]:
                        struct.pack_into("<H", replay, ip - h["y"] + 1, h["replay"] + t - h["y"])
                elif op == 0x94:
                    table = _u16(u.code, ip + 1)
                    entries = switch_entries(u.code, table)[0]
                    if h["x"] <= table < h["end"] or any(h["x"] <= t < h["end"] for _, t in entries):
                        raise GraftError("a switch at US %#x would move with the replay" % ip)
            self.code[h["replay"] : h["replay"] + len(replay)] = replay
            self.code[h["back"] : h["back"] + 3] = b"\x90" + struct.pack("<H", h["end"])

        # US code that points into an overwritten site
        for p, t, kind, src, case in self._us_code_refs():
            for h in self.hunks:
                if h["x"] < t < h["end"]:
                    if t < h["y"]:
                        raise GraftError("US %s at %#x goes into the replaced range" % (kind, p))
                    struct.pack_into("<H", self.code, p, h["replay"] + t - h["y"])
                    self.log.append("US %s at %#x now goes into the replay" % (kind, p))
                elif t == h["x"] and kind != "code":
                    # Keep going through the DC block only when the DC's own twin of this jump enters the block.
                    twin = self.pair_back.get(src)
                    goes_in = None
                    if twin is not None and self.d.code[twin] == u.code[src]:
                        if case is None:
                            goes_in = _u16(self.d.code, twin + 1)
                        else:
                            ents = switch_entries(self.d.code, _u16(self.d.code, twin + 1))[0]
                            goes_in = ents[case][1] if case < len(ents) else None
                    if goes_in == h["lo"]:
                        continue
                    struct.pack_into("<H", self.code, p, h["replay"])
                    self.log.append("US %s at %#x skips the DC block" % (kind, p))

        new_events = [(k, i, self.function(f)) for k, i, f in self.new_events]
        repointed = [(k, i, self.function(f)) for k, i, f in self.replaced_events]
        for h in self.hunks:
            self.code[h["x"] : h["x"] + 3] = b"\x90" + struct.pack("<H", h["at"])
        return self._image(new_events, repointed)

    def _us_code_refs(self):
        """(byte offset of a u16 code address, its target, kind, instruction ip, switch case) in the US code."""
        u = self.u
        for ip, (op, _) in sorted(u.insns.items()):
            if op in JUMPS:
                yield ip + 1, _u16(u.code, ip + 1), "jump", ip, None
            elif op == 0x16:
                yield ip + 1, _u16(u.code, ip + 1), "code", ip, None
            elif op == 0x94:
                for k, (p, t) in enumerate(switch_entries(u.code, _u16(u.code, ip + 1))[0]):
                    yield p, t, "switch", ip, k

    def _image(self, new_events, repointed) -> bytes:
        u = self.u
        code = bytes(self.code) + bytes(-len(self.code) % 16)
        data = bytes(self.data) + bytes(-len(self.data) % 16)
        if len(code) >= 0x10000 or len(data) >= 0x10000:
            raise GraftError("a segment would pass 64 KiB")
        head = bytearray(u.raw[: u.code0])
        for kind, eid, at in repointed:
            hits = 0
            for p, k, table, count, _ in u._event_sections():
                if k != kind:
                    continue
                for e in range(count):
                    q = p + table + 8 * e
                    if struct.unpack_from("<I", head, q)[0] == eid:
                        struct.pack_into("<H", head, q + 6, at)
                        hits += 1
            if not hits:
                raise GraftError("event %d/%d not found" % (kind, eid))
            self.log.append("event %d/%d now runs the DC function at %#x" % (kind, eid, at))
        for kind, eid, at in new_events:
            # Read the list from `head`: an event added before this one already took a slot.
            for p, k, table, count, units in u._event_sections(head):
                if k != kind:
                    continue
                if table + (count + 1) * 8 > units * 16:  # full: one more 16-byte unit, the code moves along
                    at_end = p + units * 16
                    head[at_end:at_end] = bytes(16)
                    struct.pack_into("<H", head, p + 6, units + 1)
                    struct.pack_into("<H", head, 6, _u16(head, 6) + 1)
                struct.pack_into("<IHH", head, p + table + count * 8, eid, 0, at)
                struct.pack_into("<H", head, p + 10, count + 1)
                self.log.append("event %d/%d added at %#x" % (kind, eid, at))
                break
            else:
                raise GraftError("the US has no kind %d event section" % kind)
        raw = bytearray(head) + code + data
        struct.pack_into("<HH", raw, 8, len(code) // 16, len(data) // 16)
        out = Script(bytes(raw))
        lost = [ip for ip in u.insns if ip not in out.insns and not any(h["x"] < ip < h["end"] for h in self.hunks)]
        if lost and not repointed:
            raise GraftError("US instruction %#x is no longer reachable" % lost[0])
        moved = {(k, i) for k, i, _ in repointed}
        want = [e for e in u.events if e[:2] not in moved] + list(repointed) + list(new_events)
        if sorted(out.events) != sorted(want):
            raise GraftError("the event list came out as %s, not %s" % (sorted(out.events), sorted(want)))
        check_script(out)
        return bytes(raw)


def check_script(s: Script) -> None:
    """Every jump, switch case and call in `s` lands on an instruction (or function) start, every string operand points
    at a NUL-terminated string inside the data segment, and the grafted code decodes to the same instructions the walk
    found."""
    starts = set(s.insns)
    funcs = set(s.call_targets())
    for ip, (op, ln) in s.insns.items():
        if op in JUMPS:
            if _u16(s.code, ip + 1) not in starts:
                raise GraftError("jump at %#x lands inside an instruction" % ip)
        elif op == 0x94:
            for _, t in switch_entries(s.code, _u16(s.code, ip + 1))[0]:
                if t not in starts:
                    raise GraftError("switch at %#x lands inside an instruction" % ip)
        elif op == 0x1B:
            t = _u16(s.code, ip + 1)
            if t not in funcs or t + 2 > len(s.code):
                raise GraftError("call at %#x goes outside the code" % ip)
        elif op == 0x15:
            off = _u16(s.code, ip + 1)
            if off >= len(s.data) or s.data.find(b"\x00", off) < 0:
                raise GraftError("string at %#x points outside the data" % ip)
        if ip + ln > len(s.code):
            raise GraftError("instruction at %#x runs past the code" % ip)


# ---------------------------------------------------------------------------- the scenes

# Map script -> what to take from the DC build of it. ("block", dc_ip) copies the DC-only block that starts there;
# ("event", kind, id) adds a DC-only event; ("replace_event", kind, id) runs the DC's version of an event.
SCENES: Dict[str, Dict[str, List[tuple]]] = {
    # Goreme: MS_00_U sets reg8[0x334] 1 -> 99, GT_04_U and GT_03_U play the scene, then it becomes 2.
    "Lucia and Veronica": {
        "FIELD/MPS/MS_00_U.MSC": [("block", 0x5EC0)],
        "FIELD/MPS/GT_04_U.MSC": [("block", 0x6012)],
        "FIELD/MPS/GT_03_U.MSC": [("block", 0x63A4)],
    },
    # Florence: on entering FI_00_U with flag 75 set and flags 10719 and 7065 clear; sets 7065.
    "Anastasia's Fortune": {"FIELD/MPS/FI_00_U.MSC": [("block", 0x6CA3)]},
    # Yokohama warehouses: NPCs 100 and 101 and their talk event while flag 105 is set and 9634 clear.
    "The Currymen": {"FIELD/MPS/RE_03_U.MSC": [("block", 0x4BB9), ("event", 0, 100)]},
    # Japanese village: the first talk with event 111 while flag 8413 is clear.
    "Joachim in Japan": {"FIELD/MPS/IN_00_U.MSC": [("block", 0x814E), ("block", 0x8177)]},
    # Jimote's treasure-chest game: the DC's event 4 adds a fourth, 1000 Cash round once flag 84 is set and
    # the game has found a Shadow Hearts save (param 1024). The US helper it calls already has that round's boxes and
    # its prize, the Mr. Meiyuan card (item 2708, flag 3413), which Pierre trades for the Beautiful Fool dress.
    "The Mr. Meiyuan Card": {"FIELD/MPS/WI_13_U.MSC": [("replace_event", 0, 4)]},
    # Japanese village outskirts: once flag 84 is set, Shintaro stands in KT_03_U (start block). Event 3, before the
    # Sea of Woods is cleared (flag 106 clear, 8411 clear), tells of the red light and opens world map location 45
    # (JU_01_U); it sets 8411. Event 4, after the Sea of Woods (106 set) and while 8412 is clear, gives Yuri the
    # Panda/Kappa (item 595, weapon 83) and sets 8412. The US map has no dialogue, so the talk helpers are copied too.
    "Shintaro and the Sea of Woods": {
        "FIELD/MPS/KT_03_U.MSC": [("block", 0x27BA), ("event", 0, 3), ("event", 0, 4)],
    },
}


def graft_map(dc_raw: bytes, us_raw: bytes, steps: List[tuple], text: Callable[[bytes], bytes]) -> Tuple[bytes, List[str]]:
    g = Graft(dc_raw, us_raw, text)
    for step in steps:
        if step[0] == "block":
            g.add_block(step[1])
        elif step[0] == "event":
            g.add_event(step[1], step[2])
        elif step[0] == "replace_event":
            g.replace_event(step[1], step[2])
        else:
            raise GraftError("unknown step %r" % (step,))
    return g.build(), g.log


def lines_needed(dc_raw: bytes, us_raw: bytes, steps: List[tuple]) -> List[bytes]:
    """The Japanese lines a graft would add (ones the US has no official text for), for translating ahead."""
    seen: List[bytes] = []

    def note(raw: bytes) -> bytes:
        if raw not in seen:
            seen.append(raw)
        return b"?"

    graft_map(dc_raw, us_raw, steps, note)
    return seen

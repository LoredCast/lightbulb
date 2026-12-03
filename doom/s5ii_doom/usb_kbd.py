#!/usr/bin/env python3
"""
Interactive USB keyboard feeder for Lumix S5 II background-task Doom.

Writes Doom key events into s5ii_keyring_t at cached VA 0x1_C8C0_F100
(physical/uncached 0x4_C8C0_F100, high-ring L2[38]) using op 0x76 (16-bit atomic writes).

Launch Doom in background task mode first (param0 = 0x00050078 = BG + warp E1M1 + 120s),
then run:
    sudo python3 usb_kbd.py --execute

Controls (terminal raw mode):
    w/s or Up/Down   : Move forward / backward
    a/d or Left/Right: Turn left / right
    q/e              : Strafe left / right
    f / Space        : Fire (Ctrl) / Use (Space)
    Enter / Esc      : Select / Menu
    1..7             : Select weapon
    x / Ctrl-C       : Request clean Doom exit (flags = 1)
"""

import argparse
import os
import select
import struct
import sys
import termios
import time
import tty

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

KEYRING_VA_CACHED   = 0x1_C8C0_F100  # op 0x76 index 0x64607880 -> PA 0x4_C8C0_F100
TELEMETRY_VA_CACHED = 0x1_C8C0_F000  # op 0x75 read-only -> PA 0x4_C8C0_F000 (NEVER op 0x48!)
LOG_VA_CACHED       = 0x1_C8C0_0000  # op 0x75 read-only -> PA 0x4_C8C0_0000
KEYRING_MAGIC       = 0x4B455953     # "KEYS"

STAGE_NAMES = {
    0: "idle",
    1: "main_start",
    2: "wad_loading",
    3: "wad_ok",
    4: "bg_spawned",
    5: "doom_init",
    6: "running",
    7: "exiting",
}

MAGIC_NAMES = {
    0xD0000001: "RUNNING",
    0xD0000002: "CLEAN_EXIT",
    0xD000EEEE: "ERROR",
}

# Doom key codes from doomgeneric/doomkeys.h
KEY_RIGHTARROW = 0xAE
KEY_LEFTARROW  = 0xAC
KEY_UPARROW    = 0xAD
KEY_DOWNARROW  = 0xAF
KEY_STRAFE_L   = 0xA0
KEY_STRAFE_R   = 0xA1
KEY_USE        = 0xA2
KEY_FIRE       = 0xA3
KEY_ESCAPE     = 27
KEY_ENTER      = 13
KEY_TAB        = 9

CHAR_TO_DOOM = {
    "w": KEY_UPARROW,
    "s": KEY_DOWNARROW,
    "a": KEY_LEFTARROW,
    "d": KEY_RIGHTARROW,
    "q": KEY_STRAFE_L,
    "e": KEY_STRAFE_R,
    "f": KEY_FIRE,
    " ": KEY_USE,
    "\r": KEY_ENTER,
    "\n": KEY_ENTER,
    "\t": KEY_TAB,
    "y": ord("y"),
    "n": ord("n"),
}
for digit in "1234567":
    CHAR_TO_DOOM[digit] = ord(digit)

ESC_SEQ_TO_DOOM = {
    "[A": KEY_UPARROW,
    "[B": KEY_DOWNARROW,
    "[C": KEY_RIGHTARROW,
    "[D": KEY_LEFTARROW,
}


class KeyFeeder:
    def __init__(self, execute: bool, keyring_va: int = KEYRING_VA_CACHED):
        self.execute = execute
        self.keyring_va = keyring_va
        self.cam = None
        self.head = 0
        if execute:
            from s5ii_usb_check import S5IIReadOnly
            from s5ii_poke76 import index_from_va, write16
            self._S5IIReadOnly = S5IIReadOnly
            self._index_from_va = index_from_va
            self._write16 = write16
            self.cam = S5IIReadOnly(timeout=500)

    def _recover_usb(self):
        """Reset and reopen the USB debug handle if the service task wedges."""
        if self.cam is not None:
            try:
                self.cam.dev.reset()
            except Exception:
                pass
            try:
                self.cam.close()
            except Exception:
                pass
            self.cam = None
        time.sleep(0.35)
        self.cam = self._S5IIReadOnly(timeout=500)

    def _w16(self, offset: int, val: int):
        va = self.keyring_va + offset
        if not self.execute:
            print(f"[DRY-RUN] write16 VA=0x{va:09x} val=0x{val & 0xFFFF:04x}")
            return
        idx = self._index_from_va(va)
        for attempt in range(2):
            try:
                self._write16(self.cam, idx, val & 0xFFFF)
                return
            except Exception:
                if attempt == 0:
                    self._recover_usb()
                else:
                    raise

    def init_mailbox(self):
        self.head = 0
        self._w16(0x04, 0)  # head = 0
        self._w16(0x08, 0)  # tail = 0
        self._w16(0x0C, 0)  # flags = 0
        self._w16(0x00, KEYRING_MAGIC & 0xFFFF)
        self._w16(0x02, (KEYRING_MAGIC >> 16) & 0xFFFF)

    def send_key(self, doom_key: int, pressed: bool):
        slot = self.head & 63
        ev = (doom_key & 0xFF) | (0x100 if pressed else 0x000)
        self._w16(0x10 + slot * 2, ev)
        self.head = (self.head + 1) & 0xFFFF
        self._w16(0x04, self.head)

    def pulse_key(self, doom_key: int, hold_ms: int = 80):
        self.send_key(doom_key, True)
        if self.execute:
            time.sleep(hold_ms / 1000.0)
        self.send_key(doom_key, False)

    def request_exit(self):
        self._w16(0x0C, 1)  # flags |= 1 -> clean Doom exit & tk_exd_tsk()

    def read_ring75(self, va_cached: int, length: int) -> bytes:
        """Read high-ring DRAM via op 0x75 (NEVER op 0x48 on the video ring)."""
        if length <= 0:
            return b""
        if not self.execute:
            return b"\x00" * length
        if self.cam is None:
            from s5ii_usb_check import S5IIReadOnly
            self._S5IIReadOnly = S5IIReadOnly
            self.cam = S5IIReadOnly(timeout=500)
        base_idx = (va_cached - 0x1_0000_0000) // 2
        out = bytearray()
        words = (length + 1) // 2
        for i in range(words):
            ok = False
            for attempt in range(4):
                try:
                    _, rbuf, ok2 = self.cam.xfer(0x08, 0x75, struct.pack("<I", base_idx + i), verbose=False)
                    if ok2 and len(rbuf) >= 6 and rbuf[3] == 0x36:
                        out += rbuf[4:6]
                        ok = True
                        break
                except Exception:
                    if attempt == 1:
                        self._recover_usb()
                    else:
                        time.sleep(0.05 * (attempt + 1))
            if not ok:
                raise RuntimeError(f"op 0x75 read failed at VA 0x{va_cached + i * 2:x}")
        return bytes(out[:length])

    def read_telemetry(self) -> dict:
        raw = self.read_ring75(TELEMETRY_VA_CACHED, 56)
        vals = struct.unpack("<14I", raw)
        names = (
            "magic", "stage", "frames", "tics", "elapsed_ms", "exit_code",
            "wad_size", "num_lumps", "heap_used", "log_len", "loaded_size",
            "param0", "bg_tskid", "wad_dfs_rc",
        )
        return dict(zip(names, vals))

    def close(self):
        if self.cam is not None:
            self.cam.close()


def format_telemetry(t: dict) -> str:
    m = t["magic"]
    st = t["stage"]
    m_str = MAGIC_NAMES.get(m, f"0x{m:08x}")
    st_str = STAGE_NAMES.get(st, f"stage_{st}")
    fps = (t["frames"] * 1000.0 / t["elapsed_ms"]) if t["elapsed_ms"] > 0 else 0.0
    return (
        f"magic=0x{m:08x} ({m_str}) stage={st} ({st_str})\n"
        f"frames={t['frames']} tics={t['tics']} elapsed={t['elapsed_ms']} ms (~{fps:.1f} fps) exit_code=0x{t['exit_code']:x}\n"
        f"wad_size={t['wad_size']} lumps={t['num_lumps']} dfs_rc=0x{t['wad_dfs_rc']:x} "
        f"heap_peak={t['heap_used']} log_len={t['log_len']}\n"
        f"loaded={t['loaded_size']} param0=0x{t['param0']:08x} bg_tskid=0x{t['bg_tskid']:x}"
    )


def main():
    ap = argparse.ArgumentParser(description="S5 II background Doom USB keyboard feeder & telemetry reader")
    ap.add_argument("--execute", action="store_true", help="open live USB (04DA:2370) for op 0x76 writes / op 0x75 reads")
    ap.add_argument("--hold-ms", type=int, default=90, help="key hold duration in ms")
    ap.add_argument("--quit-only", action="store_true", help="only send clean-exit flag (flags=1)")
    ap.add_argument("--status", action="store_true", help="read-only telemetry peek via op 0x75 (Class R)")
    ap.add_argument("--log-tail", type=int, default=0, help="with --status, also read last N bytes of ASCII log via op 0x75")
    ap.add_argument("--keyring-va", type=lambda x: int(x, 0), default=KEYRING_VA_CACHED,
                    help=f"cached VA of s5ii_keyring_t (default: 0x{KEYRING_VA_CACHED:x})")
    args = ap.parse_args()

    feeder = KeyFeeder(execute=args.execute, keyring_va=args.keyring_va)
    try:
        if args.status:
            if not args.execute:
                print(f"[DRY-RUN] would read 56 B telemetry via op 0x75 @ VA 0x{TELEMETRY_VA_CACHED:09x}")
                if args.log_tail > 0:
                    print(f"[DRY-RUN] would read last {args.log_tail} B of log via op 0x75 @ VA 0x{LOG_VA_CACHED:09x}")
                return
            telem = feeder.read_telemetry()
            print(format_telemetry(telem))
            if args.log_tail > 0 and telem["log_len"] > 0:
                ll = min(telem["log_len"], 0xE000)
                n = min(args.log_tail, ll)
                start = (ll - n) & ~1
                raw = feeder.read_ring75(LOG_VA_CACHED + start, ll - start)
                txt = "".join(chr(b) if 32 <= b < 127 or b in (9, 10, 13) else "." for b in raw)
                print(f"--- LOG tail ({len(raw)} B from +0x{start:x}) ---")
                print(txt)
            return

        if args.quit_only:
            feeder.request_exit()
            pa = 0x4_0000_0000 + (args.keyring_va - 0x1_0000_0000) + 0x0C
            print(f"Clean exit flag sent (PA 0x{pa:x} = 1).")
            return

        feeder.init_mailbox()
        if not args.execute:
            print("DRY RUN mode (pass --execute for live USB). Simulating W, Fire, Quit:")
            feeder.pulse_key(KEY_UPARROW, args.hold_ms)
            feeder.pulse_key(KEY_FIRE, args.hold_ms)
            feeder.request_exit()
            return

        print("Live USB keyboard active! WASD/Arrows=move, F=fire, Space=use, Enter/Esc, X=clean exit.")
        fd = sys.stdin.fileno()
        old = termios.tcgetattr(fd)
        try:
            tty.setraw(fd)
            while True:
                ch = sys.stdin.read(1)
                if not ch or ch == "\x03" or ch.lower() == "x":
                    feeder.request_exit()
                    break
                if ch == "\x1b":
                    if select.select([sys.stdin], [], [], 0.02)[0]:
                        seq = sys.stdin.read(2)
                        dk = ESC_SEQ_TO_DOOM.get(seq)
                        if dk is not None:
                            feeder.pulse_key(dk, args.hold_ms)
                    else:
                        feeder.pulse_key(KEY_ESCAPE, args.hold_ms)
                    continue
                dk = CHAR_TO_DOOM.get(ch.lower())
                if dk is not None:
                    feeder.pulse_key(dk, args.hold_ms)
        finally:
            termios.tcsetattr(fd, termios.TCSADRAIN, old)
        print("\nClean exit requested.")
    finally:
        feeder.close()


if __name__ == "__main__":
    main()

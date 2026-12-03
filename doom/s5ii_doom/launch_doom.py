#!/usr/bin/env python3
"""
One-command repeatable launcher / status / clean-exit tool for native S5 II Freedoom (T7).

Behavior:
  - Default mode is DRY-RUN (no USB writes). Pass --execute for live Class V runs.
  - Everything is volatile as of now.
  - Verifies stock words at op-0x66 handler (0x1_1FCF02D0) and TSK4302 hook sites
    (0x1_1D0A_BA10, 0x1_1D0A_BB80) before arming.
  - Uses op 0x75 (NEVER op 0x48) for any high-ring telemetry/log reads.

SD card final tidy layout (only 2 files required at SD root):
  \\DOOM.TXT      -> built s5ii_doom/build/DOOM.TXT
  \\FREEDOOM.WAD  -> Freedoom Phase 1 IWAD (28,795,076 B)

Typical usage (camera booted in Service Mode: hold PLAYBACK + AF ON + Power ON):
  1. Dry-run check (shows exact param0 and steps):
       python3 s5ii_doom/launch_doom.py
  2. Standard launch (auto-WAD, BG task, E1M1 warp, AF HUD hidden, 300 s timer):
       sudo python3 s5ii_doom/launch_doom.py --execute
  3. Untethered launch (no timer limit — exit via DISP+Q chord on camera):
       sudo python3 s5ii_doom/launch_doom.py --execute --duration 0
  4. Launch with 28-chunk USB-driven WAD preload (faster recovery if ring dirty):
       sudo python3 s5ii_doom/launch_doom.py --execute --preload-wad
  5. Read-only telemetry & log tail (Class R, if USB remains alive / after exit):
       sudo python3 s5ii_doom/launch_doom.py --status --log-tail 512 --execute
  6. Request clean exit over USB (writes keyring flags = 1):
       sudo python3 s5ii_doom/launch_doom.py --quit --execute

Expected USB behavior at launch (T4):
  The host USB debug device (04DA:2370) frequently drops shortly after launching
  native Doom while the game continues running untethered on the camera LCD.
  Control the game with native camera buttons and exit cleanly via DISP + Q
  (restores GR1 HUD, unhooks TSK4302, clears port-2 to 0xFA, deletes DOOM task).
"""

from __future__ import annotations

import argparse
import os
import struct
import sys
import time
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_ROOT))
sys.path.insert(0, str(Path(__file__).resolve().parent))

# param0 bit definitions (must match s5ii_doom/s5ii_runtime.h)
PARAM_DUR_MASK      = 0x0000FFFF
PARAM_WARP_E1M1     = 1 << 16  # -warp 1 1
PARAM_FORCE_WAD     = 1 << 17  # force DFS reload of \FREEDOOM.WAD
PARAM_BG_TASK       = 1 << 18  # spawn T-Kernel BG task & return to op 0x66
PARAM_NO_SUPPRESS   = 1 << 19  # keep stock UI reacting to K19 buttons
PARAM_NO_NATIVE_KEY = 1 << 20  # disable TSK4302 hook (USB kbd only)
PARAM_HIDE_GR1      = 1 << 21  # OSAL-safe Pipe-0 GR1 hide (T1 AF HUD removal)
PARAM_AUDIO         = 1 << 22  # OSAL-safe 48 kHz 24-bit 2ch audio via AVIO_AUDIO_Play_*
PARAM_AUDIO_TONE    = 1 << 23  # 667 Hz sine on the audible [31:8] lane (implies AUDIO)
PARAM_AUDIO_UNCACHED = 1 << 24  # pass the uncached 0x4_ ring alias to AVIO_AUDIO_Play_Start (HDMAC PA test)
PARAM_CODEC_PROBE   = 1 << 25  # read-only Cirrus CS47Lxx + GPIO PDR + audio RAM probe (sync, exits immediately)

# Proven stock anchor addresses & words (MC8223 FW 3.7)
HANDLER_VA        = 0x1_1FCF02D0
HANDLER_UNCACHED  = 0x4_1FCF02D0
HANDLER_STOCK     = 0xAA0003E4
TSK4302_SITE_A_VA = 0x1_1D0A_BA10
TSK4302_SITE_A_OK = 0x97FFFCAC
TSK4302_SITE_B_VA = 0x1_1D0A_BB80
TSK4302_SITE_B_OK = 0x97F09EBC
TRAMP_SLOT_VA     = 0x1_1FCF0270
TRAMP_SLOT_UNC    = 0x4_1FCF0270
CAVE_PARAM0_VA    = 0x1_1FCF0200

TELEMETRY_VA_CACHED = 0x1_C8C0_F000
KEYRING_VA_CACHED   = 0x1_C8C0_F100
LOG_VA_CACHED       = 0x1_C8C0_0000

DEFAULT_WAD_SIZE  = 28_795_076
DEFAULT_CHUNK     = 1 << 20  # 1 MiB
LOADER_BIN        = REPO_ROOT / "s5ii_doom" / "build" / "s5ii_m6_doom_loader_payload.bin"
WAD_READ_BIN      = REPO_ROOT / "s5ii_m5_dfs_wad_chunk_read_payload.bin"
WAD_VERIFY_BIN    = REPO_ROOT / "s5ii_m5_wad_verify_payload.bin"


def compute_param0(args: argparse.Namespace) -> int:
    if getattr(args, "codec_probe", False):
        return PARAM_CODEC_PROBE
    dur = max(0, min(3600, int(args.duration)))
    if args.sync and dur == 0:
        dur = 20  # sync mode inside op 0x66 must always be bounded
    p = dur & PARAM_DUR_MASK
    if not args.no_warp:
        p |= PARAM_WARP_E1M1
    if args.force_wad:
        p |= PARAM_FORCE_WAD
    if not args.sync:
        p |= PARAM_BG_TASK
    if args.no_suppress:
        p |= PARAM_NO_SUPPRESS
    if args.no_native_key:
        p |= PARAM_NO_NATIVE_KEY
    if not args.no_hide_gr1:
        p |= PARAM_HIDE_GR1
    if args.audio or args.audio_tone or args.audio_uncached:
        p |= PARAM_AUDIO
    if args.audio_tone:
        p |= PARAM_AUDIO_TONE
    if args.audio_uncached:
        p |= PARAM_AUDIO_UNCACHED
    return p


def describe_param0(p: int) -> str:
    if p & PARAM_CODEC_PROBE:
        return "CODEC_PROBE(RO,sync,no_audio,no_wad)"
    flags = []
    dur = p & PARAM_DUR_MASK
    flags.append(f"dur={'unlimited(DISP+Q)' if dur == 0 else f'{dur}s'}")
    flags.append("BG" if (p & PARAM_BG_TASK) else "SYNC")
    if p & PARAM_WARP_E1M1:
        flags.append("warp=E1M1")
    if p & PARAM_FORCE_WAD:
        flags.append("force_wad")
    if p & PARAM_NO_SUPPRESS:
        flags.append("no_suppress")
    if p & PARAM_NO_NATIVE_KEY:
        flags.append("no_native_key")
    if p & PARAM_HIDE_GR1:
        flags.append("hide_GR1(T1)")
    if p & PARAM_AUDIO:
        flags.append("audio(AVIO_Play:24b/2ch)")
    if p & PARAM_AUDIO_TONE:
        flags.append("audio_tone(667Hz sine)")
    if p & PARAM_AUDIO_UNCACHED:
        flags.append("audio_uncached(0x4_ring)")
    return ", ".join(flags)


def open_cam(timeout_ms: int = 12000, retries: int = 20):
    from s5ii_usb_check import S5IIReadOnly
    for _ in range(retries):
        try:
            return S5IIReadOnly(timeout=timeout_ms)
        except Exception:
            time.sleep(0.5)
    raise SystemExit("ERROR: cannot open 04DA:2370 (boot holding PLAYBACK + AF ON, or battery-pull).")


def reset_usb_device() -> bool:
    import usb.core
    d = usb.core.find(idVendor=0x04DA, idProduct=0x2370)
    if d is None:
        return False
    try:
        d.reset()
        return True
    except Exception:
        return False


def recover_cam(cam, wait_s: float = 4.0):
    try:
        cam.close()
    except Exception:
        pass
    reset_usb_device()
    time.sleep(wait_s)
    return open_cam()


def preload_wad(cam, wad_size: int = DEFAULT_WAD_SIZE, chunk: int = DEFAULT_CHUNK):
    import s5ii_m5_fbscan as fb
    if not WAD_READ_BIN.exists() or not WAD_VERIFY_BIN.exists():
        raise SystemExit(
            f"ERROR: preload payloads missing ({WAD_READ_BIN.name} / {WAD_VERIFY_BIN.name}). "
            "Omit --preload-wad to use s5ii_main auto-WAD DFS loading."
        )
    readp = WAD_READ_BIN.read_bytes()
    verp = WAD_VERIFY_BIN.read_bytes()
    fb.write_block(cam, fb.PAYLOAD_VA, readp)

    off = 0
    idx = 0
    t_start = time.time()
    while off < wad_size:
        ln = min(chunk, wad_size - off)
        ok = False
        for attempt in range(3):
            try:
                fb.write_block(cam, 0x1_1FCF02C0, (0).to_bytes(4, "little"))
                fb.write_block(cam, 0x1_1FCF0220, off.to_bytes(8, "little"))
                fb.write_block(cam, 0x1_1FCF0228, ln.to_bytes(4, "little"))
                fb.arm_branch(cam)
                try:
                    fb.trigger(cam)
                except Exception:
                    pass
                t0 = time.time()
                while True:
                    m = fb.read32(cam, 0x4_1FCF02C0)
                    if m == 0x44444444:
                        break
                    if time.time() - t0 > 45:
                        raise TimeoutError("WAD chunk marker timeout")
                    time.sleep(0.15)
                op = fb.read32(cam, 0x4_1FCF02B0) & 0xFFFF
                rd = fb.read32(cam, 0x4_1FCF02B4) & 0xFFFF
                cl = fb.read32(cam, 0x4_1FCF02B8) & 0xFFFF
                n = fb.read32(cam, 0x4_1FCF02BC)
                if op == 0 and rd == 0 and cl == 0 and n == ln:
                    ok = True
                    break
                print(f"  chunk {idx} bad status: open=0x{op:x} read=0x{rd:x} close=0x{cl:x} n={n}/{ln}", flush=True)
            except Exception as exc:
                print(f"  chunk {idx} retry {attempt + 1} ({type(exc).__name__})", flush=True)
                cam = recover_cam(cam)
                fb.write_block(cam, fb.PAYLOAD_VA, readp)
        if not ok:
            raise SystemExit(f"ERROR: WAD preload failed at chunk {idx} (off=0x{off:x})")
        off += ln
        idx += 1
        if idx % 7 == 0 or off >= wad_size:
            print(f"  preloaded {off / 1048576:.1f} / {wad_size / 1048576:.1f} MiB ({time.time() - t_start:.0f}s)", flush=True)

    fb.write_block(cam, fb.PAYLOAD_VA, verp)
    fb.arm_branch(cam)
    try:
        fb.trigger(cam)
    except Exception:
        pass
    time.sleep(0.3)
    hdr = fb.read32(cam, 0x4_1FCF02C4)
    lumps = fb.read32(cam, 0x4_1FCF02C8)
    playpal = fb.read32(cam, 0x4_1FCF02CC)
    print(f"WAD verify: header=0x{hdr:08x} lumps={lumps} playpal_sum=0x{playpal:x}", flush=True)
    if hdr != 0x44415749 or lumps == 0:
        raise SystemExit("ERROR: WAD verify failed (header != IWAD)")
    return cam


def main() -> int:
    ap = argparse.ArgumentParser(
        description="Repeatable one-command launcher & control UX for native S5 II Freedoom (T7)"
    )
    ap.add_argument("--execute", action="store_true",
                    help="perform live USB operations (default is dry-run)")
    ap.add_argument("--duration", type=int, default=300,
                    help="run duration in seconds (default 300; 0 = unlimited in BG mode, exit via DISP+Q)")
    ap.add_argument("--no-warp", action="store_true",
                    help="boot into title/attract mode instead of -warp 1 1")
    ap.add_argument("--no-hide-gr1", action="store_true",
                    help="leave Pipe-0 GR1 AF-focus overlay visible (default hides GR1 via T1 OSAL API)")
    ap.add_argument("--audio", action="store_true",
                    help="enable T13 48 kHz 24-bit 2ch audio via Panasonic AVIO_AUDIO_Play_* (param0 bit 22)")
    ap.add_argument("--audio-tone", action="store_true",
                    help="emit a 667 Hz sine on the audible [31:8] lane (param0 bits 22+23)")
    ap.add_argument("--audio-uncached", action="store_true",
                    help="pass the uncached 0x4_ ring alias to AVIO_AUDIO_Play_Start (HDMAC PA test; param0 bit 24)")
    ap.add_argument("--codec-probe", action="store_true",
                    help="run read-only Cirrus CS47Lxx + GPIO PDR + audio RAM probe in op 0x66 and exit (param0 bit 25; zero writes, no audio, no WAD)")
    ap.add_argument("--force-wad", action="store_true",
                    help="force s5ii_main to DFS-reload \\FREEDOOM.WAD even if resident in ring")
    ap.add_argument("--preload-wad", action="store_true",
                    help="preload \\FREEDOOM.WAD in 28x1 MiB chunks before launching DOOM.TXT")
    ap.add_argument("--sync", action="store_true",
                    help="run synchronously inside op 0x66 (blocks USB; bounded duration)")
    ap.add_argument("--no-suppress", action="store_true",
                    help="do not suppress stock camera UI on TSK1019 button presses")
    ap.add_argument("--no-native-key", action="store_true",
                    help="disable TSK4302 native camera controls (USB keyboard only)")
    ap.add_argument("--status", action="store_true",
                    help="Class R read-only telemetry check via op 0x75 (0x1_C8C0_F000)")
    ap.add_argument("--log-tail", type=int, default=0,
                    help="with --status, read last N bytes of ASCII log via op 0x75")
    ap.add_argument("--quit", action="store_true",
                    help="send clean-exit flag (keyring flags=1) via op 0x76")
    ap.add_argument("--recover", action="store_true",
                    help="reset USB debug interface (04DA:2370) and verify stock anchors")
    ap.add_argument("--loader", type=Path, default=LOADER_BIN,
                    help=f"stage-1 cave loader binary (default: {LOADER_BIN})")
    args = ap.parse_args()

    if args.status or args.quit:
        from usb_kbd import KeyFeeder, format_telemetry
        feeder = KeyFeeder(execute=args.execute, keyring_va=KEYRING_VA_CACHED)
        try:
            if args.status:
                if not args.execute:
                    print(f"[DRY-RUN] Class R status peek: op 0x75 @ VA 0x{TELEMETRY_VA_CACHED:09x} (56 B)")
                    if args.log_tail > 0:
                        print(f"[DRY-RUN] Class R log tail: last {args.log_tail} B @ VA 0x{LOG_VA_CACHED:09x}")
                    return 0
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
                return 0
            if args.quit:
                feeder.request_exit()
                print("Clean-exit request written (keyring flags=1).")
                return 0
        finally:
            feeder.close()

    if args.recover:
        if not args.execute:
            print("[DRY-RUN] would USB-reset 04DA:2370, reopen, and verify stock handler/hook anchors.")
            return 0
        import s5ii_m5_fbscan as fb
        reset_usb_device()
        time.sleep(3.0)
        cam = open_cam()
        try:
            h = fb.read32(cam, HANDLER_UNCACHED)
            wa = fb.read32(cam, TSK4302_SITE_A_VA)
            wb = fb.read32(cam, TSK4302_SITE_B_VA)
            print(f"handler=0x{h:08x} ({'OK' if h == HANDLER_STOCK else 'MODIFIED'})")
            print(f"site_A =0x{wa:08x} ({'OK' if wa == TSK4302_SITE_A_OK else 'MODIFIED'})")
            print(f"site_B =0x{wb:08x} ({'OK' if wb == TSK4302_SITE_B_OK else 'MODIFIED'})")
        finally:
            cam.close()
        return 0

    param0 = compute_param0(args)
    if not args.loader.exists():
        raise SystemExit(f"ERROR: loader payload not found: {args.loader} (run `make -C s5ii_doom`)")
    loader_bytes = args.loader.read_bytes()
    if len(loader_bytes) > 0x200 or (len(loader_bytes) & 1):
        raise SystemExit(f"ERROR: invalid loader size {len(loader_bytes)} B (must be even, <= 512 B)")

    print(f"S5 II Native Doom Launcher (T7)")
    print(f"  loader : {args.loader} ({len(loader_bytes)} B)")
    print(f"  param0 : 0x{param0:08x} ({describe_param0(param0)})")
    if args.codec_probe:
        print("  WAD    : skipped (read-only codec/GPIO probe)")
    else:
        print(f"  WAD    : {'28-chunk USB preload' if args.preload_wad else 'auto-WAD in s5ii_main (DFS)'}")

    if not args.execute:
        print("\n[DRY-RUN] No USB traffic sent. Plan:")
        print(f"  1. Open 04DA:2370 and verify stock anchors:")
        print(f"       0x{HANDLER_VA:09x} == 0x{HANDLER_STOCK:08x}")
        print(f"       0x{TSK4302_SITE_A_VA:09x} == 0x{TSK4302_SITE_A_OK:08x}")
        print(f"       0x{TSK4302_SITE_B_VA:09x} == 0x{TSK4302_SITE_B_OK:08x}")
        print(f"  2. Zero 32 B cave trampoline slot @ 0x{TRAMP_SLOT_VA:09x} if non-zero")
        if args.codec_probe:
            print("  3. Skip WAD preload (probe exits before WAD/GR1/audio/Doom)")
        elif args.preload_wad:
            print("  3. Preload \\FREEDOOM.WAD (28 x 1 MiB chunks) into 0x1_C27E_0000 and verify IWAD")
        else:
            print("  3. Skip USB chunk preload (s5ii_main validates or DFS-loads \\FREEDOOM.WAD)")
        print(f"  4. Write param0=0x{param0:08x} @ 0x{CAVE_PARAM0_VA:09x}, loader @ 0x1_1FCF0000, arm branch, trigger op 0x66")
        if args.codec_probe:
            print("  5. Read log via: sudo python3 s5ii_doom/launch_doom.py --status --log-tail 2048 --execute")
        else:
            print("  5. Note (T4): host USB may drop at launch while Doom keeps running untethered; exit via DISP+Q.")
        print("\nRe-run with --execute for a live Class V run.")
        return 0

    import s5ii_m5_fbscan as fb
    cam = open_cam()
    try:
        # Use the stable op-0x75 physical read for preflight; op 0x48 wedges
        # the service link after a previous game session.
        h = fb.read32_75(cam, HANDLER_VA)
        wa = fb.read32_75(cam, TSK4302_SITE_A_VA)
        wb = fb.read32_75(cam, TSK4302_SITE_B_VA)
        print(f"Anchors: handler=0x{h:08x} siteA=0x{wa:08x} siteB=0x{wb:08x}", flush=True)
        if h != HANDLER_STOCK:
            raise SystemExit(f"REFUSING: handler 0x{h:08x} != stock 0x{HANDLER_STOCK:08x} (battery-pull required)")
        if wa != TSK4302_SITE_A_OK or wb != TSK4302_SITE_B_OK:
            raise SystemExit("REFUSING: TSK4302 hook site mismatch (active hook or wrong FW — battery-pull required)")

        slot = fb.read_bytes75(cam, TRAMP_SLOT_VA, 32)
        if any(slot):
            fb.write_block(cam, TRAMP_SLOT_VA, b"\x00" * 32)
            print("Cleared cave trampoline slot (0x1_1FCF0270..0x28F).", flush=True)

        if args.preload_wad and not args.codec_probe:
            cam = preload_wad(cam)

        fb.write_block(cam, CAVE_PARAM0_VA, param0.to_bytes(8, "little"))
        fb.write_block(cam, fb.PAYLOAD_VA, loader_bytes)
        fb.arm_branch(cam)
        print(f"Triggering op 0x66 -> \\DOOM.TXT (param0=0x{param0:08x})...", flush=True)
        try:
            fb.trigger(cam)
        except Exception as exc:
            print(f"Trigger returned/timed out ({type(exc).__name__}) — expected if auto-WAD or USB drop.", flush=True)

        time.sleep(0.6)
        try:
            vals = {
                name: fb.read32_75(cam, 0x1_1FCF0000 + off)
                for name, off in (("open", 0x2B0), ("read", 0x2B4), ("close", 0x2B8),
                                  ("bytes", 0x2BC), ("marker", 0x2C0), ("ret/tskid", 0x2C4))
            }
            print("Cave status:", " ".join(f"{k}=0x{v:x}" for k, v in vals.items()), flush=True)
        except Exception as exc:
            print(f"USB debug link dropped after trigger ({type(exc).__name__}) — NORMAL (T4): Doom runs untethered.", flush=True)

        if args.codec_probe:
            print("Probe complete. Read output with: sudo python3 s5ii_doom/launch_doom.py --status --log-tail 2048 --execute", flush=True)
        else:
            print("Watch LCD for E1M1. Press DISP+Q on camera for clean exit & stock OSD restore.", flush=True)
    finally:
        try:
            cam.close()
        except Exception:
            pass
    return 0


if __name__ == "__main__":
    sys.exit(main())

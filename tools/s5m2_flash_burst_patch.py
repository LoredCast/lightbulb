#!/usr/bin/env python3
"""
LUMIX S5M2 服务模式读写工具（协议来源：LoredCast/lightbulb 的 s5ii_usb_check.py / s5ii_poke76.py）

帧格式（CLASS_LEN: 0x08->16B）：
  f[0]=class, f[1]=0x00, f[2]=0xFF, f[3]=op, f[4:]=operands
  f[L-2]=sum(f[1:L-2])&0xFF, f[L-1]=0

一次交互：
  ctrl(0x40,0,0,0) -> bulk OUT 帧 -> ctrl(0x40,0,0,1) -> bulk IN 读 1 字节 class
  -> ctrl(0x40,0,0,1) -> bulk IN 读 CLASS_LEN[class] 字节正文

读：
  op 0x75, operand = u32 index, index = (VA - 0x1_0000_0000) // 2，回 2 字节
  op 0x48, operand = 0x00, 0x03, u64 VA（要求 bit31=0），回 4 字节
写：
  op 0x76, operand = u32 index + u16 value（PA = 0x4_0000_0000 + 2*index）

用法：
  python lumix_svc.py --wait 600                 # 等相机进服务模式并读签名
  python lumix_svc.py --peek 0x11CD35E14 16
  python lumix_svc.py --dump 0x11CD30000 0x1000 out.bin
  python lumix_svc.py --gate --execute           # 把闪光灯门 tst/cset 改成恒 0
"""
import sys, time, struct, argparse, binascii

import usb.core
import usb.util

VID, PID = 0x04DA, 0x2370
REQ = 0x40
CLASS_LEN = {0x08: 16, 0x01: 1030, 0x02: 32774, 0x03: 8198, 0x04: 4102, 0x05: 106, 0x10: 262}
CACHE_BASE = 0x1_0000_0000
UNCACHED_BASE = 0x4_0000_0000

# 已定位的闪光灯门控点（S5M2 V3.7 app_main）
# 实测（真机读回确认）：
#   0x11CD35E1C  ldrb w0,[x0,#0x15]      0x39405400
#   0x11CD35E20  tst  w0,#0xC0           0x721A041F
#   0x11CD35E24  cset w0,ne              0x1A9F07E0   <- 补丁点
#   0x11CD35E28  strb w0,[x19,#0x50]     0x39014260   写进 AE/曝光结构 +0x50
#   0x11CD36260/64/68 为同一逻辑的副本
GATE_VA = 0x11CD35E24
GATE_VA_2 = 0x11CD36268
GATE_STOCK_CSET = 0x1A9F07E0   # cset w0, ne  （需与相机读回一致才动）
GATE_PATCH_MOV0 = 0x52800000   # mov w0, #0

BACKEND = None
try:
    import usb.backend.libusb1 as _l
    BACKEND = _l.get_backend()
except Exception:
    pass
if BACKEND is None:
    # 显式定位 libusb_package 自带的 DLL（get_libusb1_backend 在部分调用方式下会失败）
    try:
        import os, glob, libusb_package
        _root = os.path.dirname(libusb_package.__file__)
        _dll = glob.glob(os.path.join(_root, "**", "libusb-1.0.dll"), recursive=True)
        if not _dll:
            _dll = glob.glob(os.path.join(_root, "**", "libusb*.dll"), recursive=True)
        if _dll:
            import usb.backend.libusb1 as _l
            BACKEND = _l.get_backend(find_library=lambda name: _dll[0])
    except Exception as e:
        print(f"[!] 没有 libusb 后端: {e}")


def index_from_va(va):
    if va < CACHE_BASE or (va & 1):
        raise ValueError("VA must be even and >= 0x1_0000_0000")
    return (va - CACHE_BASE) // 2


def build_frame(cls, op, operands=b""):
    L = CLASS_LEN[cls]
    f = bytearray(L)
    f[0] = cls
    f[1] = 0x00
    f[2] = 0xFF
    f[3] = op
    f[4:4 + len(operands)] = operands
    f[L - 2] = sum(f[1:L - 2]) & 0xFF
    f[L - 1] = 0x00
    return bytes(f)


class Cam:
    def __init__(self, cfg=0, timeout=1500):
        self.timeout = timeout
        self.dev = usb.core.find(idVendor=VID, idProduct=PID, backend=BACKEND)
        if self.dev is None:
            raise SystemExit("04DA:2370 不在线（相机没进服务模式？）")
        try:
            self.dev.set_configuration(cfg if cfg else None)
        except Exception:
            pass
        self.cfg = self.dev.get_active_configuration()
        self.intf = self.cfg[(0, 0)]
        usb.util.claim_interface(self.dev, self.intf.bInterfaceNumber)

        # Windows 上 set_configuration 之后需要显式 reset 一次端点状态
        self.ep_out = self.ep_in = self.ep_int = None
        for ep in self.intf:
            d = usb.util.endpoint_direction(ep.bEndpointAddress)
            t = usb.util.endpoint_type(ep.bmAttributes)
            if d == usb.util.ENDPOINT_OUT and t == usb.util.ENDPOINT_TYPE_BULK:
                self.ep_out = ep
            elif d == usb.util.ENDPOINT_IN and t == usb.util.ENDPOINT_TYPE_BULK:
                self.ep_in = ep
            elif d == usb.util.ENDPOINT_IN and t == usb.util.ENDPOINT_TYPE_INTR:
                self.ep_int = ep
        if not (self.ep_out and self.ep_in):
            raise SystemExit("找不到 bulk 端点")
        self.mps = self.ep_in.wMaxPacketSize or 512

    def setup(self, windex):
        self.dev.ctrl_transfer(REQ, 0, 0, windex, None, timeout=self.timeout)

    def read_bulk_exact(self, expected_len):
        buf = bytearray()
        deadline = time.monotonic() + max(3.0, self.timeout / 1000.0 + expected_len / 50000.0)
        while len(buf) < expected_len and time.monotonic() < deadline:
            rem = expected_len - len(buf)
            req = ((rem + self.mps - 1) // self.mps) * self.mps
            chunk = self.ep_in.read(req, timeout=self.timeout).tobytes()
            if not chunk:
                break
            buf += chunk
            if len(chunk) < self.mps:
                break
        return bytes(buf)

    def xfer(self, cls, op, operands=b"", verbose=False):
        frame = build_frame(cls, op, operands)
        if verbose:
            print(f"  TX cls=0x{cls:02x} op=0x{op:02x} ({len(frame)}B) {frame[:24].hex()}")
        self.setup(0)
        self.ep_out.write(frame, timeout=self.timeout)
        self.setup(1)
        tbuf = self.ep_in.read(self.mps, timeout=self.timeout).tobytes()
        if len(tbuf) != 1:
            raise RuntimeError(f"类型字节长度异常 {len(tbuf)}B: {tbuf[:16].hex()}")
        rcls = tbuf[0]
        rlen = CLASS_LEN.get(rcls, 16)
        self.setup(1)
        rbuf = self.read_bulk_exact(rlen)
        ok = len(rbuf) >= 6 and rbuf[-1] == 0 and rbuf[-2] == (sum(rbuf[1:-2]) & 0xFF)
        if verbose:
            print(f"  RX cls=0x{rcls:02x} len={len(rbuf)} csum_ok={ok} {rbuf[:16].hex()}")
        return rcls, rbuf, ok

    # ---- 读 2 字节（op 0x75）----
    def read16(self, index):
        rcls, rbuf, ok = self.xfer(0x08, 0x75, struct.pack("<I", index))
        if len(rbuf) < 6 or rbuf[3] != 0x36:
            raise RuntimeError(f"0x75 回包异常: {rbuf[:16].hex()}")
        return int.from_bytes(rbuf[4:6], "little")

    # ---- 读 4 字节（op 0x48），要求 VA 的 bit31 == 0 ----
    def read32(self, va):
        if va & 3:
            raise ValueError("0x48 需要 4 字节对齐")
        if (va >> 31) & 1:
            raise ValueError("0x48 的 VA bit31 置位，改用 0x75")
        ops = bytes((0x00, 0x03)) + struct.pack("<Q", va)
        rcls, rbuf, ok = self.xfer(0x08, 0x48, ops)
        if len(rbuf) < 9 or rbuf[3] != 0x49 or rbuf[4] != 0x03:
            raise RuntimeError(f"0x48 回包异常 @0x{va:x}: {rbuf[:16].hex()}")
        return int.from_bytes(rbuf[5:9], "little")

    def read_block(self, va, length, pace=0.002, retries=5):
        out = bytearray()
        for off in range(0, length, 4):
            cur = va + off
            last = None
            for attempt in range(retries):
                try:
                    out += self.read32(cur).to_bytes(4, "little")
                    last = None
                    break
                except Exception as e:
                    last = e
                    try:
                        self.ep_in.read(self.mps, timeout=15)
                    except Exception:
                        pass
                    time.sleep(0.02 * (attempt + 1))
            if last is not None:
                raise last
            time.sleep(pace)
        return bytes(out)

    def write16(self, index, value):
        value &= 0xFFFF
        rcls, rbuf, ok = self.xfer(0x08, 0x76, struct.pack("<IH", index, value))
        if len(rbuf) < 6 or rbuf[3] != 0x01:
            raise RuntimeError(f"0x76 回包异常: {rbuf[:16].hex()}")
        return rbuf

    def write32(self, va, value):
        idx = index_from_va(va)
        self.write16(idx, value & 0xFFFF)
        time.sleep(0.002)
        self.write16(idx + 1, (value >> 16) & 0xFFFF)


def hexdump(buf, base, limit=256):
    for i in range(0, min(len(buf), limit), 16):
        ch = buf[i:i + 16]
        print(f"  {base + i:09X}  " + " ".join(f"{c:02x}" for c in ch).ljust(47) +
              "  " + "".join(chr(c) if 32 <= c < 127 else "." for c in ch))


def find_wait(secs):
    t0 = time.time()
    while True:
        d = usb.core.find(idVendor=VID, idProduct=PID, backend=BACKEND)
        if d is not None:
            return True
        if time.time() - t0 > secs:
            return False
        time.sleep(1)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--wait', type=int, default=0)
    ap.add_argument('--cfg', type=int, default=0)
    ap.add_argument('--timeout', type=int, default=1500)
    ap.add_argument('--peek', nargs='+', metavar='VA')
    ap.add_argument('--idx', type=lambda s: int(s, 0))
    ap.add_argument('--write-idx', nargs=2, metavar=('IDX', 'VAL'))
    ap.add_argument('--write-va', nargs=2, metavar=('VA', 'VAL'))
    ap.add_argument('--dump', nargs=3, metavar=('VA', 'LEN', 'OUT'))
    ap.add_argument('--gate', action='store_true', help='检查/修补闪光灯门控点')
    ap.add_argument('--combo', action='store_true',
                    help='推荐组合 = --burstfix + --nometer：三档统一帧间隔 + 跳过第2张起的超差重测')
    ap.add_argument('--nometer', action='store_true',
                    help='不测光补丁：参数包里的“闪光就绪”强制 0，闪光引擎照常触发')
    ap.add_argument('--burstfix', action='store_true',
                    help='P6：帧间隔基准强制为 --burst-units（默认 1111≈9fps），并让 250ms 下限失效')
    ap.add_argument('--burst-units', type=int, default=None, metavar='U',
                    help='帧间隔，0.1ms 单位：1111=9fps / 1500=6.7fps / 833=12fps / 1000=10fps')
    ap.add_argument('--ttlfast', type=int, metavar='MS',
                    help='[实验性·真机已观察到副作用] 把闪光引擎 5 处 80ms 节拍改为 MS；'
                         '实测会使连拍间隔变得随机，勿用于正式拍摄')
    ap.add_argument('--sched', action='store_true',
                    help='纯调度档：只改 5 处 80ms 步超时（默认 10ms=1 tick），'
                         '不碰模式判别、测光、帧间隔；触点最少，可单独回滚')
    ap.add_argument('--sched-ms', type=int, metavar='MS', default=None,
                    help='--sched 的步超时值（默认 10；定时器 10ms 量化，<10 按 10）')
    ap.add_argument('--sched-skip', metavar='VA[,VA]', default='',
                    help='--sched 时保留 80ms 的站点，例如 0x11D349560')
    ap.add_argument('--flashfix', action='store_true',
                    help='一键：不测光补丁 + 闪光节拍压缩（默认 10ms）')
    ap.add_argument('--wait280', type=int, metavar='MS',
                    help='[危险] 两处 mov #0x118(280) 复核为【预闪功率】（与 Luminol TTL_PF_FALLBACK 一致），不是延时；改动会改变曝光，仅在明确要试功率时用，建议 150~300')
    ap.add_argument('--lockfix', action='store_true',
                    help='测光锁直通：0x11CE6D210 b.ne -> nop。cc in {5,6}(FP-MANUAL/WIRELESS) 时也走 c1=1 锁定分支')
    ap.add_argument('--flashburst', action='store_true',
                    help='一键落地：--burstfix(1111) + --lockfix + --ttlfast 20')
    ap.add_argument('--audit', action='store_true',
                    help='只读状态板：打印所有补丁位点当前字与库存值比对，给出"这台现在打的是哪一档"')
    ap.add_argument('--meter-tol', type=float, metavar='MULT',
                    help='放大测光公差锁阈值（纯数据，不改代码）：|新值-上次| 超过阈值才重测，'
                         '倍率抬高=更多帧复用上一帧测光结果')
    ap.add_argument('--meter-tol-abs', type=int, metavar='N',
                    help='直接给阈值绝对值 0..65535（与 --meter-tol 二选一）')
    ap.add_argument('--meter-tol-show', action='store_true',
                    help='只打印当前测光公差锁阈值，不修改')
    ap.add_argument('--execute', action='store_true')
    args = ap.parse_args()

    if args.combo:
        args.burstfix = True
        args.nometer = True
        print("[*] --combo = --burstfix + --nometer")

    if args.flashburst:
        args.burstfix = True
        args.lockfix = True
        if args.ttlfast is None:
            args.ttlfast = 20
        print("[*] --flashburst = --burstfix(1111) + --lockfix + --ttlfast 20")

    if args.flashfix:
        args.nometer = True
        if args.ttlfast is None:
            args.ttlfast = 10

    sched_skip = set()
    if args.sched_skip:
        for tok in args.sched_skip.replace(' ', '').split(','):
            if tok:
                sched_skip.add(int(tok, 0))

    if args.sched:
        if args.ttlfast is None:
            args.ttlfast = args.sched_ms or 10
        tag = f'（保留 {len(sched_skip)} 处 80ms）' if sched_skip else ''
        print(f"[*] --sched = 纯调度：5 处 80ms 步超时 -> {args.ttlfast}ms{tag}")

    if args.ttlfast is not None and args.ttlfast < 10:
        print(f"[!] 定时器按 10ms 量化，(MS+9)/10，{args.ttlfast}ms 实际等于 10ms，按 10 处理")
        args.ttlfast = 10

    if not find_wait(args.wait):
        print("[!] 没等到 04DA:2370。请按住 PLAYBACK + AF 开机进服务模式，再插 USB。")
        return 2

    cam = Cam(cfg=args.cfg, timeout=args.timeout)
    print(f"[*] 已连接 OUT=0x{cam.ep_out.bEndpointAddress:02x} "
          f"BULK-IN=0x{cam.ep_in.bEndpointAddress:02x} cfg={cam.cfg.bConfigurationValue}")

    # 先读固件身份（model 0x0157 / fw 0x03xx），确认通道真的通
    try:
        model = cam.read32(0x10F93601C)
        fwv = cam.read32(0x10F936008)
        print(f"[*] model=0x{model:08x} (期望 0x00000157)   fw=0x{fwv:08x} (期望低 16 位 0x0374)")
    except Exception as e:
        print(f"[!] 身份读取失败: {type(e).__name__}: {e}")
        return 3

    if args.peek:
        va = int(args.peek[0], 0)
        ln = int(args.peek[1], 0) if len(args.peek) > 1 else 32
        hexdump(cam.read_block(va, (ln + 3) & ~3), va)
        return 0

    if args.idx is not None:
        print(f"idx 0x{args.idx:08x} = 0x{cam.read16(args.idx):04x}")
        return 0

    if args.write_idx:
        idx, val = int(args.write_idx[0], 0), int(args.write_idx[1], 0)
        before = cam.read16(idx)
        if not args.execute:
            print(f"DRY RUN: idx 0x{idx:08x} 0x{before:04x} -> 0x{val:04x}")
            return 0
        cam.write16(idx, val)
        after = cam.read16(idx)
        print(f"idx 0x{idx:08x}: 0x{before:04x} -> 0x{after:04x} "
              f"({'OK' if after == val else '失败'})")
        return 0 if after == val else 4

    if args.write_va:
        va, val = int(args.write_va[0], 0), int(args.write_va[1], 0)
        before = int.from_bytes(cam.read_block(va, 4), "little")
        if not args.execute:
            print(f"DRY RUN: VA 0x{va:09x} 0x{before:08x} -> 0x{val:08x}")
            return 0
        cam.write32(va, val)
        after = int.from_bytes(cam.read_block(va, 4), "little")
        print(f"VA 0x{va:09x}: 0x{before:08x} -> 0x{after:08x} "
              f"({'OK' if after == val else '失败'})")
        return 0 if after == val else 4

    if args.dump:
        va, ln, out = int(args.dump[0], 0), int(args.dump[1], 0), args.dump[2]
        data = cam.read_block(va, (ln + 3) & ~3)
        with open(out, "wb") as f:
            f.write(data)
        print(f"[*] 已写 {len(data)} 字节到 {out}")
        hexdump(data, va, 128)
        return 0

    if args.burstfix:
        # P6（docs/S5M2_P6_FORCE_FLASH_BURST_INTERVAL_2026-12-06.md）
        # 0x11CE6C384  ldrh w0,[x25,#0xe]   基准帧间隔，0.1ms 单位，由灯回报时序算出
        # 0x11CE6C394  mov w5,#0x9c4        2500 = 250ms 硬下限
        # A 把基准直接写成 units；B 让下限失效（w5 = w0，比较恒等）
        units = args.burst_units if args.burst_units else 1111
        if not 50 <= units <= 10000:
            print(f"[!] --burst-units 应在 50..10000（0.1ms 单位，即 5..1000ms），当前 {units}")
            return 3
        plan = [
            (0x11CE6C384, 0x79401F20, 0x52800000 | ((units & 0xFFFF) << 5),
             f"ldrh w0,[x25,#0xe] -> mov w0,#{units}"),
            (0x11CE6C394, 0x52813885, 0x2A0003E5,
             "mov w5,#0x9c4(250ms) -> mov w5,w0"),
        ]
        print(f"\n=== burstfix：基准帧间隔 -> {units} ({units / 10.0:.1f} ms ≈ {10000.0 / units:.1f} fps) ===")
        # 先全部校验，通过后才写：避免"下限被破但基准没改"的半补丁状态
        cur_vals, ok = [], True
        for va, stock, new, desc in plan:
            cur = int.from_bytes(cam.read_block(va, 4), "little")
            cur_vals.append(cur)
            if cur not in (stock, new):
                print(f"[!] 0x{va:09X} 读回 0x{cur:08x}，既非库存 0x{stock:08x} 也非补丁值，"
                      f"固件版本可能不是 3.7")
                ok = False
        if not ok:
            print("[!] 校验未通过，两处都不写（半补丁会让下限失效但基准不变，风险更高）")
            return 4

        for (va, stock, new, desc), cur in zip(plan, cur_vals):
            if cur == new:
                print(f"[=] 0x{va:09X} 已是补丁值")
                continue
            if not args.execute:
                print(f"DRY RUN 0x{va:09X}: 0x{cur:08x} -> 0x{new:08x}  ({desc})")
                continue
            cam.write32(va, new)
            time.sleep(0.01)
            back = int.from_bytes(cam.read_block(va, 4), "little")
            print(f"[@0x{va:09X}] 0x{cur:08x} -> 0x{back:08x} ({'OK' if back == new else '失败'})  {desc}")
            ok = ok and back == new
        print("\n写完：拔 USB -> 电源开关关机再开（别拔电池）-> 装灯 -> 单张 + 连拍各拍一段")
        print("判读：三档（MF/AF-S/AF-C）都到 ~9fps = 成立")
        print("      出现黑帧或亮度明显不足 = 灯未回电，改用 --burst-units 1500（6.7fps）")
        print("      三档仍不同速 = 差异不在 [x25+0xe]，在 0x11CE70920 的 [x23+0x470]")
        print("注意：本补丁只压帧间隔，不改变第 2 张起的超差重测；TTL 档要更快可加 --nometer")
        if args.nometer or args.ttlfast is not None or args.flashfix or args.lockfix:
            print("(继续执行其余补丁...)")
        else:
            return 0 if ok else 4

    if args.audit:
        # 只读状态板：把当前所有可打补丁位点的字读出来，和库存值比对，
        # 让真机验收的人一眼看出"这一台现在打的是哪一档"。
        sites = [
            (0x11CE6C384, 0x79401F20, 'burstfix  帧间隔来源 ldrh w0,[x25,#0xe]'),
            (0x11CE6C394, 0x52813885, 'burstfix  250ms 下限 mov w5,#0x9c4'),
            (0x11CE6D210, 0x54000081, 'lockfix   测光锁 b.ne'),
            (0x11CE6C134, 0x39414381, 'nometer   ldrb w1,[x28,#0x50]'),
            (0x11CE6D550, 0x39414280, 'nometer   ldrb w0,[x20,#0x50]'),
        ]
        sites += [(va, 0x52800A01, f'sched     步超时 mov w1,#0x50 @0x{va:X}')
                  for va in (0x11D348620, 0x11D348800, 0x11D34910C,
                             0x11D349188, 0x11D349560)]

        def decode(w):
            if w == 0xD503201F:
                return 'nop'
            if (w & 0xFFE0001F) == 0x52800000:
                return f'mov w?, #{((w >> 5) & 0xFFFF)}'
            if w == 0x2A0003E5:
                return 'mov w5,w0 (下限失效)'
            return ''

        print(f"{'VA':<12} {'当前字':<11} {'状态':<6} {'解码':<22} 说明")
        n_diff = 0
        for va, stock, desc in sites:
            try:
                w = cam.read32(va)
            except Exception as e:
                print(f"0x{va:09X} 读失败：{e}")
                continue
            same = (w == stock)
            if not same:
                n_diff += 1
            print(f"0x{va:09X} 0x{w:08X} {'库存' if same else '已改':<6} {decode(w):<22} {desc}")

        try:
            ptr = cam.read32(0x11CE6D430)
            tol = cam.read32(ptr + 0x840) & 0xFFFF if ptr >= 0x100000000 else None
        except Exception:
            tol = None
        print(f"\n测光公差锁阈值 = {tol if tol is not None else '读不到（未进拍摄态？）'}")
        print(f"共 {n_diff} 个位点与库存不同。全 0 差异 = 纯原厂。")
        return 0

    if args.meter_tol is not None or args.meter_tol_abs is not None or args.meter_tol_show:
        # 公差锁阈值：0x11CE6D234 `ldrh w2,[x2,#0x840]`，x2 = [0x11CE6D430] 的指针。
        # 0x11CE6D244 起 |新测光值 - 上次值| <= 阈值就直接复用上一帧（置 bit6、走 0xa），
        # 超过阈值才回 0xb 重测。所以放大阈值 = 更多帧不重测，纯数据、可单点回滚。
        pva, poff = 0x11CE6D430, 0x840
        try:
            ptr = cam.read32(pva)
        except Exception as e:
            print(f"[!] 读指针 0x{pva:09X} 失败：{e}")
            return 4
        if ptr < 0x100000000 or ptr & 3:
            print(f"[!] 指针 = 0x{ptr:x} 不像 RAM 指针（确认相机已进服务模式且已开机到拍摄态）")
            return 4
        word = cam.read32(ptr + poff)
        cur = word & 0xFFFF
        print(f"[*] 阈值结构 ptr=0x{ptr:09X}  +0x840 = {cur} (0x{cur:04x})")
        if args.meter_tol_show or (args.meter_tol is None and args.meter_tol_abs is None):
            print("    只读，未修改")
            return 0
        if args.meter_tol_abs is not None:
            new = max(0, min(0xFFFF, args.meter_tol_abs))
        else:
            if args.meter_tol < 1.0:
                print("[!] 倍率必须 >= 1.0（想变小请用 --meter-tol-abs）")
                return 3
            new = max(0, min(0xFFFF, int(round(cur * args.meter_tol))))
        if new == cur:
            print(f"[=] 已经是 {cur}，无需修改")
            return 0
        if not args.execute:
            print(f"DRY RUN @0x{ptr + poff:09X}: {cur} -> {new}")
            return 0
        new_word = ((word >> 16) << 16) | new
        cam.write32(ptr + poff, new_word)
        time.sleep(0.01)
        back = cam.read32(ptr + poff) & 0xFFFF
        print(f"[@0x{ptr + poff:09X}] {cur} -> {back} ({'OK' if back == new else '失败'})")
        if back != new:
            return 4
        print("阈值是 RAM 数据，关机再开机即恢复原厂值；连拍时若整组偏亮/偏暗就往回退一点。")
        others = (args.sched or args.burstfix or args.lockfix or args.nometer or args.flashfix
                  or args.ttlfast is not None or args.wait280 is not None or args.gate)
        if not others:
            return 0
        print("(继续执行其余补丁...)")

    if args.ttlfast is not None:
        # 参照 S5 的 TTL 闪光延迟优化（huaimin233/DC-S5-Flash-Delay-Fix ADAPTIVE）：
        # 把闪光引擎每帧固定的 80 ms 等待压到指定毫秒数
        ms = args.ttlfast
        stock, new = 0x52800A01, 0x52800001 | ((ms & 0xFFFF) << 5)
        sites = [0x11D348620, 0x11D348800, 0x11D34910C, 0x11D349188, 0x11D349560]
        sites = [va for va in sites if va not in sched_skip]
        ok = True
        for va in sites:
            cur = int.from_bytes(cam.read_block(va, 4), "little")
            if cur not in (stock, new):
                print(f"[!] 0x{va:09X} 读回 0x{cur:08x} != 0x{stock:08x}，跳过")
                ok = False
                continue
            if cur == new:
                print(f"[=] 0x{va:09X} 已是 {ms}ms")
                continue
            if not args.execute:
                print(f"DRY RUN 0x{va:09X}: 80ms -> {ms}ms")
                continue
            cam.write32(va, new)
            time.sleep(0.005)
            back = int.from_bytes(cam.read_block(va, 4), "little")
            print(f"[@0x{va:09X}] 0x{cur:08x} -> 0x{back:08x} ({'OK' if back == new else '失败'})")
            ok = ok and back == new
        print("\n写完用电源开关关机再开机（别拔电池），补丁会留在内存；拔电池回原厂。")
        if args.nometer or args.lockfix:
            print("(继续执行其余补丁...)")
        else:
            return 0 if ok else 4

    if args.lockfix:
        # 补丁 A：0x11CE6D210 是 handler 里的 b.ne；谓词为真(cc=5/6)时它会跳过 c1 检查、
        # 改走公差比较。nop 掉以后 cc=5/6(FP-MANUAL/WIRELESS) 也回到 c1=1 的锁定直通(状态 9)。
        lva, lstock, lnew = 0x11CE6D210, 0x54000081, 0xD503201F
        lok = True
        lcur = int.from_bytes(cam.read_block(lva, 4), 'little')
        if lcur not in (lstock, lnew):
            print(f'[!] 0x{lva:09X} 读回 0x{lcur:08x}，既非库存 0x{lstock:08x} 也非补丁值，跳过')
            lok = False
        elif lcur == lnew:
            print(f'[=] 0x{lva:09X} 已是 nop')
        elif not args.execute:
            print(f'DRY RUN 0x{lva:09X}: 0x{lcur:08x} -> 0x{lnew:08x}  (b.ne -> nop)')
        else:
            cam.write32(lva, lnew)
            time.sleep(0.01)
            lb = int.from_bytes(cam.read_block(lva, 4), 'little')
            ls = 'OK' if lb == lnew else 'NG'
            print(f'[@0x{lva:09X}] 0x{lcur:08x} -> 0x{lb:08x} ({ls})  b.ne -> nop')
            lok = lb == lnew
        if args.nometer:
            print('(继续执行不测光补丁...)')
        else:
            print('写完用电源开关关机再开机；拔电池回原厂。')
            return 0 if lok else 4

    if args.nometer:
        # 只把“给测光/曝光模块的参数包”里的闪光就绪位置 0，闪光通信引擎不动
        plan = [
            (0x11CE6C134, 0x39414381, 0x52800001, "ldrb w1,[x28,#0x50] -> mov w1,#0"),
            (0x11CE6D550, 0x39414280, 0x52800000, "ldrb w0,[x20,#0x50] -> mov w0,#0"),
        ]
        ok = True
        for va, stock, new, desc in plan:
            cur = int.from_bytes(cam.read_block(va, 4), "little")
            if cur not in (stock, new):
                print(f"[!] 0x{va:09X} 读回 0x{cur:08x}，不等于库存 0x{stock:08x}，跳过")
                ok = False
                continue
            if cur == new:
                print(f"[=] 0x{va:09X} 已是补丁值")
                continue
            if not args.execute:
                print(f"DRY RUN 0x{va:09X}: 0x{cur:08x} -> 0x{new:08x}  ({desc})")
                continue
            cam.write32(va, new)
            time.sleep(0.01)
            back = int.from_bytes(cam.read_block(va, 4), "little")
            print(f"[@0x{va:09X}] 0x{cur:08x} -> 0x{back:08x} ({'OK' if back == new else '失败'})  {desc}")
            ok = ok and back == new
        print("\n写完请：用电源开关关机再开（不是拔电池），补丁会留在内存里；拔电池即回原厂。")
        if args.flashfix:
            print(f"\n=== flashfix 完成：不测光 + 闪光节拍 {args.ttlfast}ms ===")
            print("注意：flashfix 不含帧间隔补丁；要同时压到 9fps 请加 --burstfix")
            print("接着：拔 USB -> 电源开关关机再开机 -> 装灯 -> 单张+连拍各拍一段")
            print("判读：快且仍引闪=成立；快但不闪=引擎读同一参数需拆开；仍慢=限速在回报/序列层")
        return 0 if ok else 4

    if args.wait280 is not None:
        # 0x11D3407BC / 0x11D3417FC 是 `mov w?, #0x118`(=280)，与 S5 上游
        # mod_ttl_flash.c 被替换掉的 movw r0,#280 同值，且都在“读热靴字节 +0x15 后
        # tst #0xC0”的同一函数族里，只在检测到闪光灯时才会走到。
        ms = args.wait280
        plan = [
            (0x11D3407BC, 0x52802301, 1),   # mov w1, #0x118
            (0x11D3417FC, 0x52802300, 0),   # mov w0, #0x118 -> str w0,[sp,#0x74]
        ]
        ok = True
        for va, stock, rd in plan:
            new = 0x52800000 | ((ms & 0xFFFF) << 5) | rd
            cur = int.from_bytes(cam.read_block(va, 4), "little")
            if cur not in (stock, new):
                print(f"[!] 0x{va:09X} 读回 0x{cur:08x} != 0x{stock:08x}，跳过")
                ok = False
                continue
            if cur == new:
                print(f"[=] 0x{va:09X} 已是 {ms}ms")
                continue
            if not args.execute:
                print(f"DRY RUN 0x{va:09X}: 280ms -> {ms}ms  (0x{cur:08x} -> 0x{new:08x})")
                continue
            cam.write32(va, new)
            time.sleep(0.005)
            back = int.from_bytes(cam.read_block(va, 4), "little")
            print(f"[@0x{va:09X}] 0x{cur:08x} -> 0x{back:08x} "
                  f"({'OK' if back == new else '失败'})")
            ok = ok and back == new
        print("\n写完用电源开关关机再开机（别拔电池）；拔电池回原厂。")
        print("判读：连拍变快且灯照闪=成立；曝光明显变化=这 280 是发光时长而非等待，需回滚")
        return 0 if ok else 4

    if args.gate:
        print("\n=== 闪光灯门控点检查 ===")
        results = []
        for va in (GATE_VA, GATE_VA_2):
            blk = cam.read_block(va - 16, 40)
            print(f"\n[@0x{va:09X}] 上下文 0x{va-16:X}:")
            hexdump(blk, va - 16, 40)
            word = cam.read32(va)
            results.append((va, word))
            print(f"  目标字 = 0x{word:08x}  "
                  f"{'= cset w0,ne (库存)' if word == GATE_STOCK_CSET else '(与预期不同，先别动)'}")
        if not args.execute:
            print("\nDRY RUN：确认上面是 cset w0,ne 后，加 --execute 改为 mov w0,#0")
            return 0
        for va, word in results:
            if word != GATE_STOCK_CSET:
                print(f"[!] 0x{va:X} 读回 0x{word:08x}，不等于库存值，跳过")
                continue
            cam.write32(va, GATE_PATCH_MOV0)
            time.sleep(0.01)
            back = cam.read32(va)
            print(f"[@0x{va:09X}] 0x{word:08x} -> 0x{back:08x} "
                  f"({'OK' if back == GATE_PATCH_MOV0 else '失败'})")
        print("\n完成。拔电池即恢复原厂。")
        return 0

    print("没有指定操作。用 --peek / --gate / --dump")
    return 0


if __name__ == '__main__':
    sys.exit(main())

"""--burstfix 离线回归测试（不需要相机、不需要 pyusb）。

运行：python tools/test_burstfix.py
用假 Cam 模拟读写，验证：
  1. 正常打 1111 -> 0x52808AE0 / 0x2A0003E5
  2. dry run 不写内存
  3. --burst-units 1500 -> 0x5280BB80
  4. 固件版本不符 -> 两处都不写（拒绝半补丁）
  5. units 越界 -> 退出码 3
  6. 重复执行幂等
"""
import importlib.util
import os
import sys
import types

for n in ['usb', 'usb.core', 'usb.util', 'usb.backend', 'usb.backend.libusb1']:
    sys.modules[n] = types.ModuleType(n)
sys.modules['usb'].core = sys.modules['usb.core']
sys.modules['usb'].util = sys.modules['usb.util']
sys.modules['usb'].backend = sys.modules['usb.backend']
sys.modules['usb.backend'].libusb1 = sys.modules['usb.backend.libusb1']
sys.modules['usb.backend.libusb1'].get_backend = lambda: None

PATH = os.path.join(os.path.dirname(os.path.abspath(__file__)), 's5m2_flash_burst_patch.py')
spec = importlib.util.spec_from_file_location('s5m2_flash_burst_patch', PATH)
mod = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mod)

TTL_SITES = [0x11D348620, 0x11D348800, 0x11D34910C, 0x11D349188, 0x11D349560]

STOCK = {
    0x11CE6C384: 0x79401F20,
    0x11CE6C394: 0x52813885,
    0x11CE6C134: 0x39414381,
    0x11CE6D550: 0x39414280,
    0x11CE6D210: 0x54000081,
    0x11D348620: 0x52800A01,
    0x11D348800: 0x52800A01,
    0x11D34910C: 0x52800A01,
    0x11D349188: 0x52800A01,
    0x11D349560: 0x52800A01,
}


class Endpoint:
    def __init__(self, addr):
        self.bEndpointAddress = addr


class FakeCam:
    def __init__(self, mem=None):
        self.MEM = dict(mem or STOCK)
        self.ep_out = Endpoint(0x01)
        self.ep_in = Endpoint(0x81)
        self.cfg = types.SimpleNamespace(bConfigurationValue=1)

    def read_block(self, va, n):
        return self.MEM.get(va, 0).to_bytes(4, 'little')[:n]

    def read32(self, va):
        if va == 0x10F93601C:
            return 0x157
        if va == 0x10F936008:
            return 0x00000374
        return self.MEM.get(va, 0)

    def read16(self, va):
        return self.MEM.get(va, 0) & 0xFFFF

    def write16(self, va, v):
        self.MEM[va] = v & 0xFFFF

    def write32(self, va, v):
        self.MEM[va] = v


def run(argv, mem=None):
    holder = {}

    def factory(cfg=0, timeout=1500):
        c = FakeCam(mem=mem)
        holder['cam'] = c
        return c

    mod.Cam = factory
    mod.find_wait = lambda s: True
    sys.argv = ['s5m2_flash_burst_patch.py'] + argv
    print('=' * 60)
    print('ARGS:', ' '.join(argv))
    rc = mod.main()
    print('RC =', rc)
    return rc, holder['cam']


def main():
    r1, c = run(['--burstfix', '--execute'])
    assert r1 == 0, 'case1 rc'
    assert c.MEM[0x11CE6C384] == 0x52808AE0, hex(c.MEM[0x11CE6C384])
    assert c.MEM[0x11CE6C394] == 0x2A0003E5

    r2, c2 = run(['--burstfix'])
    assert r2 == 0 and c2.MEM == STOCK, 'dry run must not write'

    r3, c3 = run(['--burstfix', '--burst-units', '1500', '--execute'])
    assert r3 == 0 and c3.MEM[0x11CE6C384] == 0x5280BB80

    bad = dict(STOCK)
    bad[0x11CE6C384] = 0xDEADBEEF
    r4, c4 = run(['--burstfix', '--execute'], mem=bad)
    assert r4 == 4, 'version mismatch should exit 4'
    assert c4.MEM == bad, 'must not write anything on mismatch'

    r5, _ = run(['--burstfix', '--burst-units', '20', '--execute'])
    assert r5 == 3, 'range guard'

    r6, _ = run(['--burstfix', '--execute'], mem={0x11CE6C384: 0x52808AE0, 0x11CE6C394: 0x2A0003E5})
    assert r6 == 0, 'idempotent'

    # 7) combo = burstfix + nometer，四处全部生效
    r7, c7 = run(['--combo', '--execute'])
    assert r7 == 0, 'combo rc'
    assert c7.MEM[0x11CE6C384] == 0x52808AE0, hex(c7.MEM[0x11CE6C384])
    assert c7.MEM[0x11CE6C394] == 0x2A0003E5, hex(c7.MEM[0x11CE6C394])
    assert c7.MEM[0x11CE6C134] == 0x52800001, hex(c7.MEM[0x11CE6C134])
    assert c7.MEM[0x11CE6D550] == 0x52800000, hex(c7.MEM[0x11CE6D550])

    # 8) flashburst = burstfix(1111) + lockfix + ttlfast 20，六处全部生效
    r8, c8 = run(['--flashburst', '--execute'])
    assert r8 == 0, 'flashburst rc'
    assert c8.MEM[0x11CE6C384] == 0x52808AE0, hex(c8.MEM[0x11CE6C384])
    assert c8.MEM[0x11CE6C394] == 0x2A0003E5, hex(c8.MEM[0x11CE6C394])
    assert c8.MEM[0x11CE6D210] == 0xD503201F, hex(c8.MEM[0x11CE6D210])
    ttl20 = 0x52800001 | (20 << 5)
    for va in TTL_SITES:
        assert c8.MEM[va] == ttl20, (hex(va), hex(c8.MEM[va]))

    # 9) lockfix 单独，只写 0x11CE6D210
    r9, c9 = run(['--lockfix', '--execute'])
    assert r9 == 0 and c9.MEM[0x11CE6D210] == 0xD503201F, 'lockfix rc'
    assert c9.MEM[0x11CE6C384] == 0x79401F20, 'lockfix must not touch burstfix sites'

    # 10) 0x11CE6D210 库存不符 -> 不写、退出 4（拒绝半补丁）
    badb = dict(STOCK)
    badb[0x11CE6D210] = 0xDEADBEEF
    r10, c10 = run(['--lockfix', '--execute'], mem=badb)
    assert r10 == 4, 'lockfix mismatch should exit 4'
    assert c10.MEM == badb, 'must not write on mismatch'

    # 11) flashburst dry run 不落盘
    r11, c11 = run(['--flashburst'])
    assert r11 == 0 and c11.MEM == STOCK, 'flashburst dry run must not write'

    # 12) sched 纯调度：只动 5 处步超时（10ms），不碰帧间隔/测光/模式
    r12, c12 = run(['--sched', '--execute'])
    assert r12 == 0, 'sched rc'
    sched10 = 0x52800001 | (10 << 5)
    for va in TTL_SITES:
        assert c12.MEM[va] == sched10, (hex(va), hex(c12.MEM[va]))
    assert c12.MEM[0x11CE6C384] == 0x79401F20, 'sched must not touch burst interval'
    assert c12.MEM[0x11CE6C134] == 0x39414381, 'sched must not touch meter'
    assert c12.MEM[0x11CE6D210] == 0x54000081, 'sched must not touch mode branch'

    # 13) sched + skip：指定站点保留 80ms，其余 20ms
    r13, c13 = run(['--sched', '--sched-ms', '20', '--sched-skip', '0x11D349560', '--execute'])
    assert r13 == 0, 'sched skip rc'
    ttl20b = 0x52800001 | (20 << 5)
    for va in TTL_SITES:
        want = 0x52800A01 if va == 0x11D349560 else ttl20b
        assert c13.MEM[va] == want, (hex(va), hex(c13.MEM[va]))

    # 14) 测光公差锁阈值：倍率放大，纯数据不改代码
    ptr = 0x117123400
    memtol = dict(STOCK)
    memtol[0x11CE6D430] = ptr
    memtol[ptr + 0x840] = 0x20
    r14, c14 = run(['--meter-tol', '2', '--execute'], mem=memtol)
    assert r14 == 0, 'meter-tol rc'
    assert c14.MEM[ptr + 0x840] == 0x40, hex(c14.MEM[ptr + 0x840])
    assert c14.MEM[0x11CE6C384] == 0x79401F20, 'meter-tol must not touch code'

    # 15) 阈值绝对值 + dry run 不落盘
    r15, c15 = run(['--meter-tol-abs', '16'], mem=memtol)
    assert r15 == 0 and c15.MEM[ptr + 0x840] == 0x20, 'meter-tol-abs dry run must not write'
    r15b, c15b = run(['--meter-tol-abs', '16', '--execute'], mem=memtol)
    assert r15b == 0 and c15b.MEM[ptr + 0x840] == 0x10, hex(c15b.MEM[ptr + 0x840])

    # 16) --audit 只读：库存状态下不应有任何写入
    import contextlib, io
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        r16, c16 = run(['--audit'], mem=dict(STOCK))
    out16 = buf.getvalue()
    assert r16 == 0 and c16.MEM == STOCK, 'audit must be read-only'
    assert '共 0 个位点' in out16, out16[-200:]

    # 17) --audit 能识别已打补丁的字
    memaud = dict(STOCK)
    memaud[0x11CE6C384] = 0x52808AE0   # mov w0,#0x457 (1111 units)
    memaud[0x11CE6D210] = 0xD503201F   # nop
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        r17, _ = run(['--audit'], mem=memaud)
    out17 = buf.getvalue()
    assert r17 == 0, 'audit rc'
    assert '共 2 个位点' in out17 and '1111' in out17 and 'nop' in out17, out17[-300:]

    print('\nALL 17 CASES PASS')


if __name__ == '__main__':
    main()


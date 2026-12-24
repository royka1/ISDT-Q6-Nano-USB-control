"""Run the patched firmware in Unicorn. Never connects to hardware.

The image cold-boots from its reset vector and then runs the charger's own
display task and window manager, one pass at a time. The power stage, sleep,
the display bus and the settings chip are simulated.

  emulate.py                  run all tests
  emulate.py --stdio          serve USB reports to the PC app's offline lab
  emulate.py --screens DIR    save pictures of the emulated display
"""
from struct import pack, unpack, calcsize
from pathlib import Path
import sys
import time
from unicorn import *
from unicorn.arm_const import *
from build import build, patched, stock

if not __debug__:
    raise RuntimeError("Tests require Python assertions")

R = [UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3]
SCREEN, SHOWN, PANEL, TASK, DC, SETTINGS = 0x1fff94e8, 0x1fff952c, 0x1fffc37c, 0x1fffc994, 0x1fffc970, 0x1fff9114
BOX, TICKS, KEY, CONTROL = 0x1ffff000, 0x1fffc330, 0x1fffc9b4, 0x1fffca52
STATUS, SET, CONFIRM, OFF = range(4)
WAITING, DONE, INVALID, BUSY, BLOCKED, CHANGED, TIMEOUT = range(1, 8)
UP, DOWN, CENTER = 16, 32, 208
LIPO4 = dict(mode=0, chem=1, cells=4, mv=4200, ma=1500)


class Charger:
    def __init__(self, image, pixels=False):
        self.cells = 0         # cells found on the balance port
        self.smart = 0         # BattGo battery
        self.fail_start = 0
        self.power = []    # what the simulated power stage was told
        self.saves = 0
        self.seq = 0
        self.pixels = {} if pixels else None
        u = self.u = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
        u.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M4)
        u.mem_map(0, 0x80000)
        u.mem_write(0, b"\xff" * 0x80000)
        u.mem_write(0x1c, bytes(4))
        u.mem_write(0x4000, image)
        u.mem_map(0x1fff8000, 0x8000)
        u.mem_map(0x20000000, 0x27000)
        u.mem_map(0x200f0000, 0x1000)
        u.mem_write(0x1fff8000, b"\xcd" * 0x8000)  # RAM is not zero at power-on
        self.peripherals()
        self.boot(image)

    def peripherals(self):
        mem, polls = {}, {}
        def rd(uc, off, size, base):
            a = base + off
            v = sum(mem.get(a + i, 0) << (8 * i) for i in range(size))
            if a == 0xe000ed00: return 0x410fc241
            if 0xe000e400 <= a < 0xe000e4f0 or 0xe000ed18 <= a < 0xe000ed24: return v & 0xf0f0f0f0
            if a >= 0xe0000000: return v
            polls[a] = polls.get(a, 0) + 1  # let "wait until ready" loops finish
            return (((1 << (8 * size)) - 1) if (polls[a] // 3) & 1 else 0) if polls[a] > 12 else v
        def wr(uc, off, size, val, base):
            polls[base + off] = 0
            for i in range(size): mem[base + off + i] = (val >> (8 * i)) & 255
        for base, size in ((0x40000000, 0x100000), (0xe0000000, 0x100000), (0x42000000, 0x2000000)):
            self.u.mmio_map(base, size, rd, base, wr, base)

    def until(self, start, end, sp, count=8_000_000):
        self.u.reg_write(UC_ARM_REG_SP, sp)
        self.u.emu_start(start | 1, end, count=count)
        pc = self.u.reg_read(UC_ARM_REG_PC)
        assert pc == end, f"stopped at {pc:#x} instead of {end:#x}"

    def boot(self, image):
        trap = []
        h = self.u.hook_add(UC_HOOK_CODE, lambda uc, a, n, _: (trap.append(a), uc.emu_stop()), None, 0x2589c, 0x2589c)
        sp, reset = unpack("<II", image[:8])
        self.until(reset & ~1, 0x257ae, sp)          # start of the scheduler
        self.until(0x1a0c0, 0x1a0ca, 0x1fffade4 + 512)  # init task has made all objects
        self.u.hook_del(h)
        assert not trap, "firmware error trap"
        self.boot_box = self.r(BOX - 4, 72)
        self.stubs()
        self.call(0x1d748)                           # USB parser set-up
        self.context = None
        for _ in range(4000):
            self.gui()
            if self.page() == (11, 0): break
        assert self.page() == (11, 0), "home screen not reached"

    def stubs(self):
        u = self.u
        def ret(v=0):
            u.reg_write(R[0], v)
            u.reg_write(UC_ARM_REG_PC, u.reg_read(UC_ARM_REG_LR))
        def hook(a, f): u.hook_add(UC_HOOK_CODE, lambda uc, a, n, _: f(), None, a, a)
        def value(a, f): hook(a, lambda: ret(f()))
        def sleep():
            self.p(TICKS, (self.g(TICKS, "I") + u.reg_read(R[0])) & 0xffffffff, "I")
            self.stage()
            ret()
            if u.reg_read(UC_ARM_REG_LR) == 0x267a3:  # end of one display pass
                self.slept = True
                u.emu_stop()
        hook(0x19e78, sleep)
        value(0x1853c, lambda: 0 if self.cells else 1)
        value(0x184e2, lambda: self.cells)
        value(0x184a4, lambda: self.smart)
        value(0x184aa, lambda: 0)
        def saved(): self.saves += 1; ret()
        hook(0x1b6a0, saved)
        self.rx = self.tx = None
        def recv(): u.mem_write(u.reg_read(R[0]), self.rx); ret(1)
        def send(): self.tx = self.r(u.reg_read(R[0]), 64); ret(1)
        hook(0x1d41c, recv)
        hook(0x1d446, send)
        # Display bus: window, repeated pixel, single pixel, command and wait
        win = [0, 0, 0, 0, 0]
        def window(): win[:] = [u.reg_read(r) for r in R] + [0]; ret()
        def paint(n):
            if self.pixels is not None:
                c, w = u.reg_read(R[0]) & 0xffff, win[2] - win[0] + 1
                for i in range(win[4], win[4] + n): self.pixels[win[0] + i % w, win[1] + i // w] = c
            win[4] += n
            ret()
        for a, f in ((0x1f524, window), (0x1f4b2, lambda: paint(u.reg_read(R[1]))), (0x1f3b4, lambda: paint(1)),
                     (0x1f3c6, ret), (0x1f4a4, ret), (0x1f4fe, ret)): hook(a, f)

    def stage(self):
        """Answer the control byte as the power task does."""
        c = self.g(CONTROL)
        if c == 1:
            if self.fail_start:
                self.p(0x1fffa6f4, self.fail_start, "I")
                self.p(CONTROL, 5)
                return
            dc = self.g(TASK + 8) == 3
            ctl = 0x1fffa6f4 + (1432 if dc else 652)
            self.p(0x1fff94f8, ctl, "I")
            self.p(ctl + 29, 14 if dc else 3)
            self.power.append(("on",) + self.live())
            self.p(CONTROL, 4)
        elif c == 3:
            self.p(self.g(0x1fff94f8, "I") + 29, 0)
            self.power.append(("off",))
            self.p(CONTROL, 4)

    # memory and calls
    def r(self, a, n): return bytes(self.u.mem_read(a, n))
    def g(self, a, f="B"): return unpack("<" + f, self.r(a, calcsize(f)))[0]
    def p(self, a, v, f="B"): self.u.mem_write(a, pack("<" + f, v))
    def call(self, pc, *args):
        for r, v in zip(R, args): self.u.reg_write(r, v)
        self.u.reg_write(UC_ARM_REG_LR, 0x71001)
        self.until(pc, 0x71000, 0x20010000)
        return self.u.reg_read(R[0])
    def page(self): return self.g(SCREEN), self.g(SCREEN + 1)
    def live(self): return self.g(TASK + 8), self.g(TASK + 4, "I"), self.g(TASK, "I")
    def state(self): return self.g(PANEL + 123)

    def gui(self, passes=1, key=0):
        """One pass of the display task ends in its 2 ms sleep."""
        u = self.u
        if key: self.p(KEY, key)
        for _ in range(passes):
            self.slept, pc = False, 0x267a2
            if self.context is None: u.reg_write(UC_ARM_REG_SP, 0x20020000); pc = 0x2674a
            else: u.context_restore(self.context)
            u.emu_start(pc | 1, 0x71000, count=60_000_000)
            assert self.slept, f"display task stuck at {u.reg_read(UC_ARM_REG_PC):#x}"
            self.context = u.context_save()

    # USB
    @staticmethod
    def packet(data, reply=False):
        inner = bytes([0x21 if reply else 0x12, len(data)]) + data
        inner += bytes([sum(inner) & 255])
        body = b"\xaa" + inner.replace(b"\xaa", b"\xaa\xaa")
        return (bytes([2 if reply else 1, len(body) + (2 if reply else 0)]) + body).ljust(64, b"\0")
    def report(self, raw):
        self.rx, self.tx = raw, None
        self.call(0x1da9a)
        return self.tx
    def exchange(self, data):
        t = self.report(self.packet(data))
        if t is None: return None
        body = t[5:t[1]].replace(b"\xaa\xaa", b"\xaa")[:-1]
        assert t[:t[1]] == self.packet(body, True)[:t[1]]
        return body
    def ask(self, action, seq=0, mode=0, chem=0, cells=0, on=0, ma=0, mv=0):
        p = self.exchange(b"\xb6Q6\x02" + pack("<6B2H", action, seq, mode, chem, cells, on, ma, mv))
        assert p and len(p) == 29 and p[:5] == b"\xb7Q6\x02" + bytes([action])
        names = "seq result page sub running wanted mode chem cells ma mv on dcma dcmv leave state nolead smart found moving".split()
        return dict(zip(names, unpack("<9B2HB2H6B", p[5:])))
    def send(self, action, **plan):
        """File one command, let the display task finish it, return the final status."""
        self.seq = (self.ask(STATUS)["seq"] + 1) & 255
        s = self.ask(action, self.seq, **plan)
        assert s["seq"] == self.seq and s["result"] == WAITING
        for _ in range(300):
            self.gui()
            s = self.ask(STATUS)
            if s["result"] != WAITING: break
        self.gui(3)
        return dict(self.ask(STATUS), result=s["result"])
    def dc(self, mv, ma, on=0): return self.send(SET, mode=3, mv=mv, ma=ma, on=on)
    def show(self, sub, row=0):  # reach a menu the way the stock screens do
        self.call(0x265c4); self.call(0x2eeaa, sub, row); self.gui(5)
    def picture(self, path):
        x0, y0 = min(x for x, _ in self.pixels), min(y for _, y in self.pixels)
        w, h = max(x for x, _ in self.pixels) - x0 + 1, max(y for _, y in self.pixels) - y0 + 1
        rgb = bytearray()
        for y in range(h):
            for x in range(w):
                c = self.pixels.get((x + x0, y + y0), 0)
                rgb += bytes([(c >> 11) * 255 // 31, (c >> 5 & 63) * 255 // 63, (c & 31) * 255 // 31])
        Path(path).write_bytes(b"P6 %d %d 255\n" % (w, h) + rgb)


if __name__ == "__main__":
    image = patched()
    if sys.argv[1:] == ["--stdio"]:
        q, last = Charger(image), time.monotonic()
        while raw := sys.stdin.buffer.read(64):
            if len(raw) != 64: raise ValueError("short HID report")
            reply = q.report(raw)
            if reply is None: raise ValueError("no response")
            sys.stdout.buffer.write(reply)
            sys.stdout.buffer.flush()
            now = time.monotonic()  # keep the emulated clock near real time
            q.gui(max(8, min(250, int((now - last) * 500))))
            last = now
    elif sys.argv[1:2] == ["--screens"]:
        out = Path(sys.argv[2])
        q = Charger(image, pixels=True)
        for name, step in (("home", lambda: q.gui(300)), ("dc-off", lambda: q.dc(12000, 1000)),
                           ("dc-on", lambda: q.dc(12000, 1000, 1)), ("dc-live", lambda: (q.dc(5100, 2000, 1), q.gui(1500))),
                           ("battery", lambda: (q.send(OFF), q.send(SET, **LIPO4)))):
            step(); q.gui(300); q.picture(out / (name + ".ppm"))
    else:
        assert build() == image, "run build.py first"
        import test_remote
        sys.exit(test_remote.main())

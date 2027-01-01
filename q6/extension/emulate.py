"""Run the patched firmware in Unicorn. Never connects to hardware.

The image cold-boots from its reset vector and then runs the charger's own
display task and window manager, one pass at a time. The power stage, sleep,
the display bus and the settings chip are simulated.

  emulate.py                  run all tests
  emulate.py --stdio          serve USB reports to the PC app's offline lab
  emulate.py --screens DIR    save pictures of the emulated display

Put Q6nano first to use that model's image instead of the Q6nanoB's.
"""
from struct import pack, unpack, calcsize
from pathlib import Path
import sys
import time
from unicorn import *
from unicorn.arm_const import *
from build import build, patched, stock
from targets import TARGETS, Q6NANOB

if not __debug__:
    raise RuntimeError("Tests require Python assertions")

R = [UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3]
STATUS, SET, CONFIRM, OFF = range(4)
WAITING, DONE, INVALID, BUSY, BLOCKED, CHANGED, TIMEOUT = range(1, 8)
UP, DOWN, CENTER = 16, 32, 208
LIPO4 = dict(mode=0, chem=1, cells=4, mv=4200, ma=1500)


class Charger:
    RETURN = 0x71000  # calls from here return to this address
    CLOCK = None

    def __new__(cls, image, pixels=False, target=Q6NANOB):
        return object.__new__(NanoCharger if target is not Q6NANOB else Charger)

    def __init__(self, image, pixels=False, target=Q6NANOB):
        t = self.t = target
        self.SCREEN, self.SHOWN, self.PANEL, self.TASK, self.DC, self.SETTINGS, self.BOX, self.TICKS, self.MENU = (
            t.data[k] for k in "screen displayed panel task dc settings mailbox ticks menu".split())
        self.cells = 0         # cells found on the balance port
        self.smart = 0         # BattGo battery
        self.fail_start = 0
        self.power = []    # what the simulated power stage was told
        self.saves = 0
        self.seq = 0
        self.pixels = {} if pixels else None
        u = self.u = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
        self.memory(image)
        self.peripherals()
        self.boot(image)

    def memory(self, image):
        u = self.u
        u.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M4)
        u.mem_map(0, 0x80000)
        u.mem_write(0, b"\xff" * 0x80000)
        u.mem_write(0x1c, bytes(4))
        u.mem_write(0x4000, image)
        u.mem_map(0x1fff8000, 0x8000)
        u.mem_map(0x20000000, 0x27000)
        u.mem_map(0x200f0000, 0x1000)
        u.mem_write(0x1fff8000, b"\xcd" * 0x8000)  # RAM is not zero at power-on

    def peripherals(self):
        mem, polls = {}, {}
        def rd(uc, off, size, base):
            a = base + off
            v = sum(mem.get(a + i, 0) << (8 * i) for i in range(size))
            if a == 0xe000ed00: return 0x410fc241
            if 0xe000e400 <= a < 0xe000e4f0 or 0xe000ed18 <= a < 0xe000ed24: return v & 0xf0f0f0f0
            if a >= 0xe0000000: return v
            if a == self.CLOCK: return v & ~12 | (v & 3) << 2  # the selected clock is running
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
        trap, t = [], self.t
        if t.trap: h = self.u.hook_add(UC_HOOK_CODE, lambda uc, a, n, _: (trap.append(a), uc.emu_stop()), None, t.trap, t.trap)
        sp, reset = unpack("<II", image[:8])
        self.until(reset & ~1, t.scheduler, sp)      # start of the scheduler
        self.until(*t.init)                          # init task has made all objects
        if t.trap: self.u.hook_del(h)
        assert not trap, "firmware error trap"
        self.boot_box = self.r(self.BOX - 4, 72)
        self.stubs()
        self.u.ctl_flush_tb()                        # code that already ran must see them too
        self.call(t.usb_init)                          # USB parser set-up
        self.context = None
        for _ in range(4000):
            self.gui()
            if self.page() == (11, 0): break
        assert self.page() == (11, 0), "home screen not reached"

    def stubs(self):
        u, t = self.u, self.t
        def ret(v=0):
            u.reg_write(R[0], v)
            u.reg_write(UC_ARM_REG_PC, u.reg_read(UC_ARM_REG_LR))
        def hook(a, f): u.hook_add(UC_HOOK_CODE, lambda uc, a, n, _: f(), None, a, a)
        def value(a, f): hook(a, lambda: ret(f()))
        def sleep():
            self.p(self.TICKS, (self.g(self.TICKS, "I") + u.reg_read(R[0])) & 0xffffffff, "I")
            self.stage()
            ret()
            if u.reg_read(UC_ARM_REG_LR) == t.gui_sleep | 1:  # end of one display pass
                self.slept = True
                u.emu_stop()
        hook(t.sleep, sleep)
        value(t.no_lead, lambda: 0 if self.cells else 1)
        value(t.cells, lambda: self.cells)
        value(t.smart, lambda: self.smart)
        value(t.smart2, lambda: 0)
        def saved(): self.saves += 1; ret()
        hook(t.saved, saved)
        self.bus(hook, ret)

    def bus(self, hook, ret):
        """USB and display of the Q6nanoB."""
        u = self.u
        self.rx = self.tx = None
        def recv(): u.mem_write(u.reg_read(R[0]), self.rx); ret(1)
        def send(): self.tx = self.r(u.reg_read(R[0]), 64); ret(1)
        hook(0x1d41c, recv)
        hook(0x1d446, send)
        # Display bus: window, repeated pixel, single pixel, command and wait
        window, paint = self.painter(ret)
        for a, f in ((0x1f524, window), (0x1f4b2, lambda: paint(u.reg_read(R[1]))), (0x1f3b4, lambda: paint(1)),
                     (0x1f3c6, ret), (0x1f4a4, ret), (0x1f4fe, ret)): hook(a, f)

    def painter(self, ret):
        u, win = self.u, [0, 0, 0, 0, 0]
        def window(): win[:] = [u.reg_read(r) for r in R] + [0]; ret()
        def paint(n, color=None):
            if self.pixels is not None:
                c, w = (u.reg_read(R[0]) if color is None else color) & 0xffff, win[2] - win[0] + 1
                for i in range(win[4], win[4] + n): self.pixels[win[0] + i % w, win[1] + i // w] = c
            win[4] += n
            ret()
        return window, paint

    def stage(self):
        """Answer the control byte as the power task does."""
        t = self.t
        c = self.g(t.control)
        if c == 1:
            if self.fail_start:
                self.p(t.failure, self.fail_start, "I")
                self.p(t.control, 5)
                return
            dc = self.g(self.TASK + 8) == 3
            ctl = t.power_dc if dc else t.power_battery
            self.p(t.power, ctl, "I")
            self.p(ctl + 29, 14 if dc else 3)
            self.power.append(("on",) + self.live())
            self.p(t.control, 4)
        elif c == 3:
            self.p(self.g(t.power, "I") + 29, 0)
            self.power.append(("off",))
            self.p(t.control, 4)

    # memory and calls
    def r(self, a, n): return bytes(self.u.mem_read(a, n))
    def g(self, a, f="B"): return unpack("<" + f, self.r(a, calcsize(f)))[0]
    def p(self, a, v, f="B"): self.u.mem_write(a, pack("<" + f, v))
    def call(self, pc, *args):
        for r, v in zip(R, args): self.u.reg_write(r, v)
        self.u.reg_write(UC_ARM_REG_LR, self.RETURN | 1)
        self.until(pc, self.RETURN, 0x20010000)
        return self.u.reg_read(R[0])
    def fn(self, name, *args): return self.call(self.t.code[name], *args)
    def page(self): return self.g(self.SCREEN), self.g(self.SCREEN + 1)
    def live(self): return self.g(self.TASK + 8), self.g(self.TASK + 4, "I"), self.g(self.TASK, "I")
    def state(self): return self.g(self.PANEL + 123)

    def gui(self, passes=1, key=0):
        """One pass of the display task ends in its 2 ms sleep."""
        u = self.u
        if key: self.p(self.t.key, key)
        for _ in range(passes):
            self.slept, pc = False, self.t.gui_sleep
            if self.context is None: u.reg_write(UC_ARM_REG_SP, 0x20020000); pc = self.t.gui
            else: u.context_restore(self.context)
            u.emu_start(pc | 1, self.RETURN, count=60_000_000)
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
        self.call(self.t.usb_task)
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
        self.fn("close_windows"); self.fn("open_menu", sub, row); self.gui(5)
    def picture(self, path):
        x0, y0 = min(x for x, _ in self.pixels), min(y for _, y in self.pixels)
        w, h = max(x for x, _ in self.pixels) - x0 + 1, max(y for _, y in self.pixels) - y0 + 1
        rgb = bytearray()
        for y in range(h):
            for x in range(w):
                c = self.pixels.get((x + x0, y + y0), 0)
                rgb += bytes([(c >> 11) * 255 // 31, (c >> 5 & 63) * 255 // 63, (c & 31) * 255 // 31])
        Path(path).write_bytes(b"P6 %d %d 255\n" % (w, h) + rgb)


class NanoCharger(Charger):
    """The first Q6 Nano: GD32F103, STM32F103-compatible, with USB buffers and an SPI display."""
    RETURN = 0x08040000
    CLOCK = 0x40021004
    LCD = dict(window=0x08020262, fill=0x080201ca, pixel=0x080204d8, data=0x0802019c, idle=(0x08020184, 0x08020196, 0x08020246))

    def memory(self, image):
        u = self.u
        u.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M3)
        u.mem_map(0x08000000, 0x41000)
        u.mem_write(0x08000000, b"\xff" * 0x41000)
        u.mem_write(0x08004000, image)
        u.mem_map(0x1ffff000, 0x1000)               # chip data: flash size and serial number
        u.mem_map(0x20000000, 0xc000)
        u.mem_write(0x20000000, b"\xcd" * 0xc000)   # RAM is not zero at power-on
        u.mem_map(0x2000e000, 0x19000)              # stacks of the emulator, not in the real chip

    def bus(self, hook, ret):
        u = self.u
        self.rx = self.tx = None
        def send():
            assert u.reg_read(R[0]) == 0x81 and u.reg_read(R[2]) == 64
            self.tx = self.r(u.reg_read(R[1]), 64)
            ret()
        hook(0x08026914, send)
        window, paint = self.painter(ret)
        def data():
            assert u.reg_read(R[1]) == 2
            paint(1, int.from_bytes(self.r(u.reg_read(R[0]), 2), "big"))
        for a, f in ((self.LCD["window"], window), (self.LCD["fill"], lambda: paint(u.reg_read(R[1]))),
                     (self.LCD["pixel"], lambda: paint(1, u.reg_read(R[1]))), (self.LCD["data"], data)): hook(a, f)
        for a in self.LCD["idle"]: hook(a, ret)

    def report(self, raw):
        self.tx = None
        self.p(0x20009440, 5, "I")          # USB is configured
        self.p(0x20001454 + 64, 1)          # the last reply has been fetched
        self.u.mem_write(0x20009064, raw)   # the USB interrupt puts a report here
        self.p(0x2000905c, 1, "I")
        self.call(self.t.usb_task)
        return self.tx


if __name__ == "__main__":
    target = TARGETS[sys.argv.pop(1)] if sys.argv[1:2] and sys.argv[1] in TARGETS else Q6NANOB
    image = patched(target)
    if sys.argv[1:] == ["--stdio"]:
        q, last = Charger(image, target=target), time.monotonic()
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
        q = Charger(image, pixels=True, target=target)
        for name, step in (("home", lambda: q.gui(300)), ("dc-off", lambda: q.dc(12000, 1000)),
                           ("dc-on", lambda: q.dc(12000, 1000, 1)), ("dc-live", lambda: (q.dc(5100, 2000, 1), q.gui(1500))),
                           ("battery", lambda: (q.send(OFF), q.send(SET, **LIPO4)))):
            step(); q.gui(300); q.picture(out / (name + ".ppm"))
    else:
        assert build(target) == image, "run build.py first"
        import test_remote
        sys.exit(test_remote.main(target))

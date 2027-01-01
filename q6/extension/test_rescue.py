"""Tests of the rescue key of the Q6nano, alone and together with the USB control. Never connects to hardware."""
from concurrent.futures import ProcessPoolExecutor
import importlib.util
import random
import traceback
from emulate import *
from build import build_rescue_only
from targets import Q6NANO as T

READ_PIN = 0x080222c6                      # ldr r0,[r0,#8]: reads one port
PORTB, PORTC, LEFT, RIGHT = 0x40010c00, 0x40011000, 1 << 13, 1 << 15
AIRCR = 0xe000ed0c
HOOK, _, PLACE = T.rescue
END = PLACE + 34
# Each image with the rescue key, and the same image without it.
PAIRS = {"rescue only": (lambda: build_rescue_only(T), lambda: stock(T)),
         "with USB control": (lambda: build(T), lambda: build(T, rescue=False))}

class Reset(Exception): pass

class Lab(NanoCharger):
    """Boots like NanoCharger, with real key levels, and records every hardware access."""
    def __new__(cls, *a, **k): return object.__new__(cls)

    def __init__(self, image, keys=lambda n: (1, 1)):
        self.keys, self.writes, self.reads, self.filler, self.polls = keys, [], [], set(), 0
        self.reset, self.ports, self.count = False, {}, 0
        super().__init__(image, target=T)

    def memory(self, image):
        super().memory(image)
        u = self.u
        def write(uc, _, a, n, v, __):
            v &= (1 << 8 * n) - 1
            self.writes.append((a, n, v))
            if a in (PORTB + 4, PORTC + 4, PORTB + 16, PORTC + 16): self.ports[a] = v
            if a == AIRCR and v & 4: self.reset = True; uc.emu_stop()
        for lo, hi in ((0x40000000, 0x400fffff), (0xe0000000, 0xe00fffff)):
            u.hook_add(UC_HOOK_MEM_WRITE, write, None, lo, hi)
        u.hook_add(UC_HOOK_MEM_READ, lambda uc, _, a, n, v, __: self.filler.add(a), None, 0x0803cd04, 0x0803cd7f)
        def pin(uc, a, n, _):
            port = uc.reg_read(R[0])
            if port not in (PORTB, PORTC): return
            left, right = self.keys(self.polls)
            self.polls += 1
            # Each key must already be an input with pull-up (mode 8) when it is read.
            shift = 20 if port == PORTB else 28
            assert self.ports[port + 4] >> shift & 15 == 8, "key read before its port was set up"
            uc.reg_write(R[0], (LEFT if left else 0) | (RIGHT if right else 0))
            uc.reg_write(UC_ARM_REG_PC, (a + 2) | 1)
        u.hook_add(UC_HOOK_CODE, pin, None, READ_PIN, READ_PIN)
        def step(uc, a, n, _): self.count += 1
        u.hook_add(UC_HOOK_CODE, step, None, PLACE, END)
        u.hook_add(UC_HOOK_CODE, step, None, 0x0801f580, 0x0801f590)
        u.hook_add(UC_HOOK_CODE, step, None, 0x080222c6, 0x080222d4)

    def until(self, *a, **k):
        try: super().until(*a, **k)
        except AssertionError:
            if self.reset: raise Reset
            raise

def resets(image, keys):
    """Boot and return the recorder if the charger asked for a reset, else None."""
    lab = []
    class Kept(Lab):
        def __init__(self, *a): lab.append(self); super().__init__(*a)
    try: Kept(image, keys)
    except Reset: return lab[0]
    return None

UP2, DOWN2 = lambda n: (1, 1), lambda n: (0, 0)

def only_small_change(new, old):
    a, b = old, new
    diff = [i + T.base for i in range(len(a)) if a[i] != b[i]]
    assert len(a) == len(b) and all(HOOK <= i < HOOK + 4 or PLACE <= i < END for i in diff)
    print("  changed bytes", len(diff))

def normal_start_is_identical(image, plain):
    # No key, or only one of the two held.
    for name, keys in (("none", UP2), ("left", lambda n: (0, 1)), ("right", lambda n: (1, 0))):
        old, new = Lab(plain, keys), Lab(image, keys)
        assert old.writes == new.writes and len(old.writes) > 400, name
        assert old.page() == new.page() == (11, 0)
        ram = [i for i, (x, y) in enumerate(zip(old.r(0x20000000, 0x9470), new.r(0x20000000, 0x9470))) if x != y]
        print("  key", name, "hardware writes", len(new.writes), "differing RAM bytes", [hex(0x20000000 + i) for i in ram])
        assert not old.filler and not new.filler, "the filler bytes are read as data"

def release_starts_normally(image, _):
    rnd = random.Random(1)
    for at in [0, 1, 2, 3, 50, 131068, 131069] + [rnd.randrange(131069) for _ in range(5)]:
        assert resets(image, lambda n: (n >= at, n >= at)) is None, at     # both let go after this many reads
    assert resets(image, lambda n: (n % 5000 > 1, n % 5000 > 1)) is None   # bouncing

def both_keys_enter_update_mode(image, plain):
    new = resets(image, DOWN2)
    assert new and new.polls == 2 * 65535
    assert resets(plain, DOWN2) is None          # nothing else reacts to both keys
    # The stock command F0 AC must do exactly the same from here on.
    old = Lab(plain)
    n = len(old.writes)
    old.u.reg_write(UC_ARM_REG_SP, 0x20010000)
    old.u.emu_start(T.rescue_code["update_mode"] | 1, 0, count=100000)
    tail = old.writes[n:]
    print("  hardware writes of the update command:", [(hex(a), hex(v)) for a, _, v in tail])
    assert old.reset and tail and new.writes[-len(tail):] == tail
    print("  instructions while checking the keys:", new.count, "=", round(new.count / 72e6 * 1000), "ms at 72 MHz and 1 clock each")

def survives_later_crashes(image, _):
    # Break the stock code right behind the rescue key, and everything that starts later.
    for name, addr in (("next call", 0x0801c184), ("task creation", 0x0801c266), ("display task", T.gui), ("USB task", T.usb_task)):
        for kind, bad in (("invalid instruction", b"\x00\xde"), ("endless loop", b"\xfe\xe7")):
            raw = bytearray(image)
            raw[addr - T.base:addr - T.base + 2] = bad
            lab = resets(bytes(raw), DOWN2)
            assert lab and [w[2] for w in lab.writes[-7:-1]] == [0x1234] * 6, (name, kind)
    if len(image) > T.end - T.base:             # any fault in the USB control: overwrite all of it
        rnd = random.Random(2)
        for junk in (b"\xff" * 4096, bytes(4096), b"\xfe\xe7" * 2048, *(rnd.randbytes(4096) for _ in range(3))):
            lab = resets(image[:T.end - T.base] + junk[:len(image) - (T.end - T.base)], DOWN2)
            assert lab and [w[2] for w in lab.writes[-7:-1]] == [0x1234] * 6
        print("  6 kinds of junk in place of the USB control rescued")
    # Limit: a crash before the rescue key cannot be rescued.
    raw = bytearray(image)
    raw[0x0801c17c - T.base:0x0801c17e - T.base] = b"\xfe\xe7"
    try: early = resets(bytes(raw), DOWN2)
    except AssertionError: early = None
    assert early is None
    print("  8 crashes rescued, a crash before the key check is not")

def package_is_valid(image, _):
    spec = importlib.util.spec_from_file_location("ff", Path(__file__).resolve().parents[2] / "flash-firmware.py")
    ff = importlib.util.module_from_spec(spec); spec.loader.exec_module(ff)
    old, new = ff.Package(ff.pack(stock(T))), ff.Package(ff.pack(image))
    assert new.plain == image
    assert new.app_size == len(image) <= new.erase_size and T.base + len(image) <= T.limit
    for k in ("model", "hardware", "version", "base", "erase_base", "erase_size"): assert getattr(old, k) == getattr(new, k), k

TESTS = [only_small_change, normal_start_is_identical, release_starts_normally, both_keys_enter_update_mode, survives_later_crashes, package_is_valid]

JOBS = [(name, test) for name in PAIRS for test in range(len(TESTS))]

def one(job):
    import io, contextlib
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        try: TESTS[job[1]](*(make() for make in PAIRS[job[0]])); ok = True
        except BaseException: ok = False; out.write(traceback.format_exc())
    return ok, out.getvalue()

if __name__ == "__main__":
    with ProcessPoolExecutor(6) as pool: results = list(pool.map(one, JOBS))
    for (name, test), (ok, text) in zip(JOBS, results):
        print("ok  " if ok else "FAIL", name + ":", TESTS[test].__name__)
        print(text, end="")
    sys.exit(not all(ok for ok, _ in results))

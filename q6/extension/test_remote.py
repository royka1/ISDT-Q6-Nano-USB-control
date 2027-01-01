"""Tests of the PC commands on the charger's own display code. See emulate.py."""
import os
import random
import traceback
from concurrent.futures import ProcessPoolExecutor
from emulate import *

RANGES = {0: [(4250, 4350), (4100, 4200), (4000, 4100), (3550, 3650), (2000, 2400)],
          1: [(3400, 3600), (3300, 3500), (3200, 3400), (2900, 3100), (1900, 1900), (1100, 1200)],
          2: [(3650, 4050), (3600, 4000), (3500, 3900), (3100, 3500)]}


def go(q, page, sub=0):
    if page == 5:  # a value list opens from its own menu row
        q.show(sub, 6 if sub == 0 else 20)
        q.gui(1, CENTER)
    else:
        q.fn("close_windows")
        q.call(q.t.goto, page, sub)
    q.gui(5)
    assert q.page() == (page, sub), (page, sub, q.page())


def check(s, **want):
    got = {k: s[k] for k in want}
    assert got == want, f"{got} instead of {want}"


def boot_and_messages(new):
    q = new()
    assert q.boot_box == b"\xcd" * 4 + bytes(64) + b"\xcd" * 4  # only our 64 bytes are touched
    check(q.ask(STATUS), result=0, page=11, running=0, wanted=0, leave=1, moving=0)
    original = new.stock()
    for m in (b"\xde\x00", b"\xe0", b"\xde\x01", b"\xb6Q6\x01\x00\x00", b"\xb6Q6\x02", b"\xb6Q6\x02" + bytes(11),
              b"\xb6Q6\x02\x05" + bytes(9), *([] if "meter" in q.t.data else [b"\xb6Q6\x02\x04" + bytes(9)]), b"\xb6Q6\x02\x47" + bytes(9), b"\x00"):
        assert q.exchange(m) == original.exchange(m), m.hex()  # everything else answers as before
    for chem in range(7):
        t = q.exchange(b"\xb6Q6\x02" + bytes([0x40 + chem]) + bytes(9))
        assert len(t) == 23 and t[:5] == b"\xb7Q6\x02" + bytes([0x40 + chem])
        assert unpack("<8H", t[7:]) == tuple(v for m in range(3) for v in (
            q.fn("get_target", 0, chem, m) & 0xffff, q.fn("get_current", 0, m))) + (24000, 5000)
    if "meter" in q.t.data:  # the same values as the stock query E4, plus the temperature
        for i, v in ((0, 19000), (4, 15700), (12, 2150)): q.p(q.t.data["meter"] + i, v, "i")
        q.p(q.t.data["meter"] + 92, 41, "b")
        assert q.exchange(b"\xb6Q6\x02\x04" + bytes(9)) == b"\xb7Q6\x02\x04" + pack("<HHib", 19000, 15700, 2150, 41)
        assert unpack("<HiH", q.exchange(b"\xe4")[2:10]) == (19000, 2150, 15700)
        q.p(q.t.data["meter"] + 12, -2150, "i")
        q.p(q.t.data["meter"] + 92, -7, "b")
        assert unpack("<ib", q.exchange(b"\xb6Q6\x02\x04" + bytes(9))[9:]) == (-2150, -7)
    q.gui(20)
    assert q.page() == (11, 0) and not q.power


def dc_values(new):
    q = new()
    for mv, ma in ((2000, 200), (12000, 1000), (5100, 5000), (30000, 200), (3300, 1500)):
        check(q.dc(mv, ma), result=DONE, page=12, sub=5, on=0, running=0, dcmv=mv, dcma=ma)
        assert not q.power and q.g(q.SETTINGS + 30, "H") == mv and q.g(q.SETTINGS + 32, "H") == ma
    for mv, ma in ((1900, 1000), (30100, 1000), (12050, 1000), (12000, 100), (12000, 5100), (12000, 1050), (0, 0), (65535, 65535)):
        check(q.dc(mv, ma, 1), result=INVALID, on=0, running=0, dcmv=3300, dcma=1500)
    check(q.send(SET, mode=3, mv=5000, ma=1000, on=2), result=INVALID)
    check(q.send(SET, mode=3, chem=1, mv=5000, ma=1000), result=INVALID)
    assert not q.power
    q.gui(3000)
    assert q.saves  # stored for the next power-on


def dc_from_every_page(new):
    for page in ((11, 0), (4, 1), (5, 0), (5, 1), (18, 0), (18, 25), (12, 0), (12, 1), (12, 2), (12, 5)):
        q = new()
        if page != (11, 0):
            go(q, *page)
        check(q.dc(12000, 1000, 1), result=DONE, page=12, sub=5, on=1, mode=3, mv=12000, ma=1000)
        assert q.power == [("on", 3, 12000, 1000)] and q.state()
        check(q.send(OFF), result=DONE, on=0, running=0, wanted=0, page=12, sub=5)
        assert q.power[-1] == ("off",)
        if page != (11, 0):
            go(q, *page)
        check(q.send(SET, **LIPO4), result=DONE, page=12, sub=0, running=0, **LIPO4)
    for page in ((3, 1), (3, 3), (17, 0), (19, 1), (12, 4), (7, 1), (25, 1), (26, 1), (1, 0)):
        q = new()
        q.p(q.SCREEN, page[0]), q.p(q.SCREEN + 1, page[1])  # these pages need more than a screen number
        before = q.r(q.SETTINGS, 72), q.r(q.TASK, 12)
        s = q.ask(SET, 1, mode=3, mv=12000, ma=1000, on=1)
        assert s["leave"] == 0 and s["result"] == WAITING
        q.u.reg_write(UC_ARM_REG_SP, 0x20010000)
        q.p(0x20011000, 1)
        q.call(entry(q), 0x20011000)
        check(q.ask(STATUS), result=BLOCKED, page=page[0], wanted=0)
        s = q.ask(SET, 2, **LIPO4, on=1)
        q.call(entry(q), 0x20011000)
        check(q.ask(STATUS), result=BLOCKED, page=page[0], wanted=0)
        assert before == (q.r(q.SETTINGS, 72), q.r(q.TASK, 12)) and not q.power
        q.ask(OFF, 3)
        q.call(entry(q), 0x20011000)
        check(q.ask(STATUS), result=DONE, wanted=6)  # OFF works on every page


def entry(q):
    """Target of the patched call that reads a key."""
    hi, lo = unpack("<2H", q.r(q.t.sites["keyboard"][0], 4))
    s, j1, j2 = hi >> 10 & 1, lo >> 13 & 1, lo >> 11 & 1
    off = s << 24 | (1 ^ j1 ^ s) << 23 | (1 ^ j2 ^ s) << 22 | (hi & 0x3ff) << 12 | (lo & 0x7ff) << 1
    return q.t.sites["keyboard"][0] + 4 + off - (s << 25)


def dc_live(new):
    for start, goal in (((5000, 1000), (12000, 3000)), ((30000, 5000), (2000, 200)), ((12000, 1000), (12000, 1500)), ((2000, 200), (30000, 5000))):
        q = new()
        q.dc(*start, 1)
        assert q.power == [("on", 3) + start]
        q.send(SET, mode=3, mv=goal[0], ma=goal[1], on=1)
        last, when = q.live()[1:], q.g(q.TICKS, "I") - 1000
        for _ in range(4000):
            now = q.live()[1:]
            if now != last:
                t = q.g(q.TICKS, "I")
                assert t - when >= 20 or when < 0, "too fast"
                last, when = now, t
                assert min(start[0], goal[0]) <= now[0] <= max(start[0], goal[0]) and min(start[1], goal[1]) <= now[1] <= max(start[1], goal[1])
            if not q.ask(STATUS)["moving"]: break
            before = now
            q.gui()
            now = q.live()[1:]
            assert abs(now[0] - before[0]) <= 100 and abs(now[1] - before[1]) <= 100, "step too large"
        check(q.ask(STATUS), moving=0, on=1, mv=goal[0], ma=goal[1], dcmv=goal[0], dcma=goal[1])
        assert len(q.power) == 1 and q.state(), "output was interrupted"
        check(q.dc(goal[0], 100, 1), result=INVALID, on=1, mv=goal[0])  # refused, still running
        assert q.power[1:] == []
    # Off in the middle of a move, from the PC, and by the charger's own key
    for off in (lambda q: q.send(OFF), lambda q: q.gui(200, CENTER)):
        q = new()
        q.dc(5000, 1000, 1)
        q.dc(30000, 1000, 1)
        q.gui(100)
        s = q.ask(STATUS)
        assert s["moving"] and 5000 < s["mv"] < 30000
        off(q)
        check(q.ask(STATUS), on=0, running=0, moving=0)
        at = q.live()
        q.gui(300)
        assert q.live() == at and q.power[-1] == ("off",) and len(q.power) <= 3
    # A set request with "on" cleared while running must not switch anything off or on
    q = new()
    q.dc(5000, 1000, 1)
    check(q.dc(6000, 1000, 0), result=DONE, on=1)
    q.gui(200)
    assert q.live() == (3, 6000, 1000) and len(q.power) == 1


def battery_values(new):
    q = new()
    for mode, rows in RANGES.items():
        for chem, (lo, hi) in enumerate(rows):
            for mv, cells, ma in ((lo, 1, 100), (hi, 6, 1000 if mode == 1 else 8000), ((lo + hi) // 20 * 10, 3, 700)):
                p = dict(mode=mode, chem=chem, cells=cells, mv=mv, ma=ma)
                check(q.send(SET, **p), result=DONE, page=12, sub=0, running=0, wanted=0, **p)
                q.gui(200)  # nothing changes afterwards
                check(q.ask(STATUS), **p)
                assert q.fn("get_target", 0, chem, mode) == mv and q.fn("get_current", 0, mode) == ma
            for bad in (dict(mv=lo - 10), dict(mv=hi + 10), dict(mv=lo + 5), dict(ma=0), dict(ma=150),
                        dict(ma=1100 if mode == 1 else 8100), dict(cells=0), dict(cells=7), dict(on=2)):
                check(q.send(SET, **{**p, **bad}), result=INVALID, **p)
    for bad in (dict(mode=0, chem=5), dict(mode=2, chem=4), dict(mode=2, chem=5), dict(mode=0, chem=6), dict(mode=4), dict(mode=255)):
        check(q.send(SET, **{**LIPO4, "mv": 1200, **bad}), result=INVALID)
    assert not q.power
    # Bytes that the USB framing has to double
    q.ask(OFF, 169)
    q.gui(5)
    check(q.send(SET, mode=2, chem=0, cells=2, mv=4010, ma=1000), seq=170, result=DONE, mv=4010)
    recent = lambda: [q.g(q.SETTINGS + 56 + 2 * i, "H") for i in range(3)]
    for ma in (1000, 2000, 3000): q.send(SET, **{**LIPO4, "ma": ma})
    assert recent() == [30, 20, 10]
    for ma, want in ((2000, [20, 30, 10]), (1000, [10, 20, 30]), (1000, [10, 20, 30]), (4000, [40, 10, 20])):
        q.send(SET, **{**LIPO4, "ma": ma})
        assert recent() == want


def battery_start(new):
    q = new()
    check(q.send(SET, **LIPO4, on=1), result=DONE, page=17, sub=0, wanted=2, running=0, leave=0)
    assert not q.power
    check(q.dc(5000, 1000, 1), result=BUSY, page=17, wanted=2)
    check(q.send(SET, **LIPO4), result=BUSY, page=17, wanted=2)
    check(q.send(CONFIRM, **{**LIPO4, "cells": 5}), result=CHANGED, wanted=2)
    check(q.send(CONFIRM, **LIPO4), result=DONE, wanted=0, page=11)
    assert q.power == [("on", 0, 4200, 1500)] and q.state()
    for other in (dict(mode=3, mv=5000, ma=1000, on=1), LIPO4, dict(LIPO4, on=1)):
        check(q.send(SET, **other), result=BUSY)
    check(q.send(CONFIRM, **LIPO4), result=BLOCKED)
    assert len(q.power) == 1 and q.live() == (0, 4200, 1500)
    check(q.send(OFF), result=DONE, running=0, wanted=0)
    assert q.power[1:] == [("off",)]
    # Off while the question is open cancels it
    q = new()
    q.send(SET, **LIPO4, on=1)
    check(q.send(OFF), result=DONE, wanted=0, page=11, running=0)
    # So does the charger's own time limit, and a late confirmation is refused
    q.send(SET, **LIPO4, on=1)
    q.gui(17000)
    check(q.ask(STATUS), wanted=0, running=0)
    check(q.send(CONFIRM, **LIPO4), result=BLOCKED)
    assert not [e for e in q.power if e[0] == "on"]
    # With a balance lead the charger counts the cells itself and does not ask
    q = new()
    check(q.ask(STATUS), nolead=1, found=0)
    q.cells = 3
    q.gui(100)
    check(q.ask(STATUS), nolead=0, found=3)
    check(q.send(SET, **LIPO4, on=1), result=CHANGED, cells=3, wanted=0, running=0)
    assert not q.power
    check(q.send(SET, **{**LIPO4, "cells": 3}, on=1), result=DONE, cells=3, page=11, wanted=0)
    assert q.power == [("on", 0, 4200, 1500)]
    q.send(OFF)
    q.power.clear()
    # Lead-acid cannot be used with a balance lead: the charger picks LiPo
    check(q.send(SET, mode=0, chem=4, cells=3, mv=2300, ma=1000, on=1), result=CHANGED, chem=1)
    # A BattGo battery reports its own cells
    q.cells, q.smart = 0, 1
    q.gui(100)
    q.p(q.t.battgo + 106, 5)
    q.gui(5)
    check(q.send(SET, **LIPO4, on=1), result=CHANGED, found=5, smart=1, wanted=0)
    assert not q.power
    q.cells, q.smart = 3, 0
    check(q.dc(5000, 1000, 1), result=DONE, running=0)  # DC is refused with a balance lead
    check(q.ask(STATUS), page=18, sub=25, running=0)
    assert not [e for e in q.power if e[0] == "on"]


def off_everywhere(new):
    q = new()
    check(q.send(OFF), result=DONE, page=11, running=0)
    for page in ((18, 3), (12, 1), (12, 0), (12, 5), (5, 0), (3, 1)):
        go(q, *page)
        check(q.send(OFF), result=DONE, running=0, wanted=0)
    # Off replaces a request that is still waiting, and never expires
    q.ask(SET, 200, mode=3, mv=12000, ma=1000, on=1)
    s = q.ask(OFF, 201)
    assert s["seq"] == 201 and s["result"] == WAITING
    q.p(q.TICKS, q.g(q.TICKS, "I") + 60000, "I")
    q.gui(300)
    check(q.ask(STATUS), result=DONE, on=0, running=0)
    assert not [e for e in q.power if e[0] == "on"]


def order_and_timeouts(new):
    q = new()
    a = dict(mode=3, mv=12000, ma=1000, on=1)
    q.ask(SET, 7, **a)
    s = q.ask(SET, 8, **{**a, "mv": 24000})
    assert s["seq"] == 7, "a second request must wait"
    q.gui(20)
    check(q.ask(STATUS), seq=7, result=DONE, mv=12000, on=1)
    q.send(OFF)
    n = len(q.power)
    last = q.ask(STATUS)["seq"]
    q.ask(SET, last, **a)  # a repeated number does nothing
    q.gui(50)
    assert len(q.power) == n
    # The display was busy for more than two seconds: forget the request
    q.ask(SET, 99, **a)
    q.p(q.TICKS, q.g(q.TICKS, "I") + 2100, "I")
    q.gui(50)
    check(q.ask(STATUS), seq=99, result=TIMEOUT, on=0, running=0)
    assert len(q.power) == n
    q.p(q.TICKS, 0xffffff00, "I")  # the clock wraps after 49 days
    check(q.dc(9000, 500, 1), result=DONE, on=1)
    q.dc(9500, 500, 1)
    q.gui(200)
    assert q.live() == (3, 9500, 500)


def start_failure(new):
    q = new()
    q.fail_start = 1 << 4
    q.dc(12000, 1000, 1)
    q.gui(100)
    s = q.ask(STATUS)
    assert s["page"] == 18 and not s["running"]
    q.fail_start = 0
    check(q.dc(12000, 1000, 1), result=DONE, on=1)


def display_follows(new):
    """Values changed on an open page look the same as on a freshly opened one."""
    def rows(steps):
        q = new(pixels=True)
        for step in steps: q.dc(*step)
        q.gui(900)
        return {at: c for at, c in q.pixels.items() if at[1] >= 107}
    fresh = rows([(12000, 1000)])
    assert rows([(5000, 3000), (12000, 1000)]) == fresh != rows([(5000, 3000)])
    on = rows([(12000, 1000, 1)])
    assert rows([(5000, 3000, 1), (12000, 1000, 1)]) == on != fresh


def keys_unchanged(new, seeds=(0,)):
    """The same random key presses give the same screens and settings as stock."""
    for seed in seeds:
        a, b, rnd = new(), new.stock(), random.Random(seed)
        for n in range(150):
            key, wait = rnd.choice((UP, DOWN, CENTER, CENTER, DOWN, 17, 33)), rnd.choice((1, 3, 30, 150))
            for q in (a, b):
                q.gui(1, key)
                q.gui(wait)
                if n % 10 == 0: q.ask(STATUS) if q is a else None
            for area, size in ((a.SCREEN, 8), (a.SHOWN, 8), (a.TASK, 12), (a.DC, 20), (a.SETTINGS, 72), (a.MENU, 128), (a.PANEL, 140)):
                assert a.r(area, size) == b.r(area, size), (seed, n, hex(area))
            assert a.power == b.power
        assert b.r(b.BOX, 64) == b"\xcd" * 64  # the stock firmware never touches the mailbox


def stack_use(new):
    """High-water mark of both stacks, compared with stock key presses."""
    def deepest(q, work):
        q.u.mem_write(0x2001f000, b"\xa5" * 0xf00)
        work(q)
        return 0x20020000 - 0x2001f000 - next(i for i, b in enumerate(q.r(0x2001f000, 0x1000)) if b != 0xa5)
    def pc(q):
        q.dc(12000, 1000, 1), q.dc(5000, 1000, 1), q.gui(300), q.send(OFF), q.send(SET, **LIPO4, on=1), q.send(CONFIRM, **LIPO4), q.send(OFF)
        for page in ((18, 3), (5, 0)): go(q, *page), q.dc(5000, 1000, 1), q.send(OFF)
    def keys(q):
        rnd = random.Random(1)
        for _ in range(300): q.gui(1, rnd.choice((UP, DOWN, CENTER))), q.gui(10)
    ours, theirs = deepest(new(), pc), deepest(new.stock(), keys)
    assert ours <= 1600, ours
    q = new()
    q.u.mem_write(0x2000f000, b"\xa5" * 0x1000)
    q.ask(SET, 1, **LIPO4)
    q.exchange(b"\xb6Q6\x02\x41" + bytes(9))
    usb = 0x1000 - next(i for i, b in enumerate(q.r(0x2000f000, 0x1000)) if b != 0xa5)
    assert usb <= 300, usb
    return f"display task {ours} of 2048 bytes (stock keys {theirs}), USB handler {usb} of 512"


def keys_unchanged_2(new): keys_unchanged(new, (1,))
def keys_unchanged_3(new): keys_unchanged(new, (2,))
def keys_unchanged_4(new): keys_unchanged(new, (3,))


TESTS = (keys_unchanged, keys_unchanged_2, keys_unchanged_3, keys_unchanged_4, dc_live, display_follows, battery_values, dc_values, dc_from_every_page, boot_and_messages, battery_start,
         off_everywhere, order_and_timeouts, start_failure, stack_use)


class Maker:
    """Boots the patched image, or the stock one to compare with."""
    def __init__(self, target): self.target, self.image = target, patched(target)
    def __call__(self, pixels=False): return Charger(self.image, pixels, self.target)
    def stock(self): return Charger(stock(self.target), target=self.target)


def run(job):
    test, name = job
    try:
        note = test(Maker(TARGETS[name]))
        return f"ok {test.__name__.replace('_', ' ')}" + (f": {note}" if note else "")
    except Exception:
        return f"FAILED {test.__name__}\n{traceback.format_exc()}"


def main(target=Q6NANOB):
    with ProcessPoolExecutor(min(8, os.cpu_count() or 1)) as pool:
        results = list(pool.map(run, [(test, target.name) for test in TESTS]))
    print(*results, sep="\n")
    return any(r.startswith("FAILED") for r in results)

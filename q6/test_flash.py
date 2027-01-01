"""Offline tests for flash-firmware.py against a simulated charger. No USB access.

The bootloader model is built from what ISD Go sends and accepts. The real
bootloader has not been read out, so its internals are an assumption here.
"""
import hashlib
import importlib.util
from pathlib import Path
import struct
import sys

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('flash_firmware', ROOT / 'flash-firmware.py')
ff = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ff)
STOCK = ROOT / 'firmware/Q6nanoB-v1.2.0.11.fwd'
USB = ROOT / 'firmware/Q6nanoB-v1.2.0.11-usb2.fwd'
PLAIN = '3c8482ddb3cfd62d24b3ff5d71fd49c3a51c38010a67f82e9d07463fd99e3cd4'  # stock image


class Charger:
    """App and bootloader modes, HID framing, erased-before-write flash, faults."""
    def __init__(self, model=b'Q6nanoB\0', status=0, faults=()):
        self.model, self.status, self.faults = model, status, set(faults)
        self.flash, self.boot, self.valid = bytearray(b'\0' * 0x80000), False, True
        self.out, self.rx, self.gone, self.writes = [], b'', False, 0
        self.extension = 0

    def connect(self, wait):
        if self.gone and wait == 0:
            raise ff.Error('No charger found on USB.')
        self.gone, self.rx, self.out = False, b'', []
        return self

    def close(self):
        pass

    def read(self, timeout):
        return self.out.pop(0) if self.out else None

    def reply(self, data):
        body = bytes([0x21, len(data)]) + data
        body += bytes([sum(body) & 255])
        body = b'\xaa' + body.replace(b'\xaa', b'\xaa\xaa')
        for i in range(0, len(body), 62):
            part = body[i:i + 62]
            self.out.append((bytes([2, len(part) + 2]) + part).ljust(64, b'\0'))

    def write(self, report):
        assert len(report) == 64 and report[0] == 1 and report[1] <= 62
        if self.gone:
            raise OSError(19, 'No such device')
        chunk = report[2:2 + report[1]]
        self.rx = chunk if chunk[:1] == b'\xaa' and chunk[1:2] == b'\x12' else self.rx + chunk
        body = self.rx[1:].replace(b'\xaa\xaa', b'\xaa')
        if len(body) < 2 or len(body) < body[1] + 3:
            assert self.boot and body[2] == 0xF4
            return self.reply(b'\xf5\0' + body[4:8] + b'\1')
        assert body[0] == 0x12 and sum(body[:-1]) & 255 == body[-1] and len(body) == body[1] + 3
        self.rx = b''
        self.command(body[2:-1])

    def command(self, p):
        c = p[0]
        if c == 0:
            self.reply(b'\x01\x91\xee\x01')
        elif c == 0xE0:
            self.reply(b'\xe1' + self.model + bytes([1, 0, 0, 2, 1, 0, 0, 0, 1, 2, 0, 11]) + self.model)
        elif c == 0xF0 and p[1] == 0xAC:
            self.reply(bytes([0xF1, self.status]))
            if not self.status:
                self.boot = self.gone = True
        elif c == 0xFC and p[1] == 0xCA:
            self.reply(b'\xfd')
            self.boot, self.gone = not self.valid, True
        elif not self.boot:
            if p[:3] == b'\xb6Q6' and p[3] == self.extension:
                assert len(p) == {1: 9, 2: 14}[p[3]] and not any(p[4:])
                self.reply(b'\xb7' + p[1:4] + bytes(21))
            return
        elif c == 0xF2:
            base, size = struct.unpack('<2I', p[2:10])
            assert (base, size) == (0x4000, 0x74000)
            self.valid = False
            self.flash[base:base + size] = b'\xff' * size
            self.reply(b'\xf3\0' + bytes([1 if 'erase' in self.faults else 0]))
        elif c == 0xF4:
            addr, data = struct.unpack('<I', p[2:6])[0], p[6:]
            assert len(data) == 128 and 0x4000 <= addr <= 0x78000 - 128 and addr % 128 == 0
            self.writes += 1
            if self.writes == 1000 and 'unplug' in self.faults:
                self.gone = True
                raise OSError(19, 'No such device')
            old = self.flash[addr:addr + 128]
            assert old in (b'\xff' * 128, data), 'write to flash that was not erased'
            self.flash[addr:addr + 128] = data
            if self.writes in (5, 700) and 'silence' in self.faults:
                return
            refuse = self.writes == 9 and 'refuse' in self.faults
            self.reply(b'\xf5\0' + p[2:6] + bytes([2 if refuse else 0]))
        elif c == 0xF6:
            base, size, total = struct.unpack('<3I', p[3:15])
            if 'corrupt' in self.faults:
                self.flash[base + 500] ^= 1
            ok = sum(ff.words(bytes(self.flash[base:base + size]))) & ff.M32 == total
            if ok:
                at = struct.unpack_from('<I', self.flash, base + 40)[0]
                self.flash[at:at + 4] = struct.pack('<I', ff.MARKER)
                self.valid = True
            self.reply(b'\xf7\0' + bytes([0 if ok else 1]))


def run(path, action=ff.upload, **kw):
    pkg, charger = ff.Package(path.read_bytes()), Charger(**kw)
    try:
        action(pkg, charger.connect, log=lambda *a, **k: None, settle=0)
        return pkg, charger, None
    except (ff.Error, OSError) as e:
        return pkg, charger, str(e)


def fails(raw, text):
    try:
        ff.Package(raw)
    except ff.Error as e:
        assert text in str(e), e
        return
    raise AssertionError('accepted a bad package')


stock = STOCK.read_bytes()
raw = ff.Package(stock).plain
assert hashlib.sha256(raw).hexdigest() == PLAIN
assert ff.pack(raw) == stock
# The first Q6 Nano runs from another address and gets its own packages
older = bytearray(b'\xff' * 0x400)
struct.pack_into('<2I', older, 0, 0x20001928, 0x08004201)
struct.pack_into('<I', older, 40, 0x08004100)
struct.pack_into('<I8s8B2I', older, 0x100, ff.MARKER, b'Q6nano', 1, 0, 0, 2, 1, 1, 0, 12, 0x08004000, 0x3a800)
older = ff.Package(ff.pack(bytes(older)))
assert (older.base, older.model, older.version) == (0x08004000, 'Q6nano', (1, 1, 0, 12))
fails(raw, 'packed first')
fails(stock[:-128], 'packed first')
fails(stock[:5000] + bytes([stock[5000] ^ 1]) + stock[5001:], 'checksum')

for path in (STOCK, USB):
    pkg, c, err = run(path)
    assert err is None and c.valid and not c.boot, err
    assert c.flash[0x4000:0x4000 + pkg.app_size] == pkg.plain
    assert c.flash[:0x4000] == bytes(0x4000) and c.writes == pkg.app_size // 128
    pkg, c, err = run(path, faults=['silence'])          # lost replies are retried
    assert err is None and c.valid and c.flash[0x4000:0x4000 + pkg.app_size] == pkg.plain, err

for kw, text, touched in [({'model': b'Q6PRO\0\0\0'}, 'Nothing was written', False),
                          ({'status': 1}, 'busy', False), ({'status': 2}, 'battery', False),
                          ({'faults': ['erase']}, 'Erase failed', True),
                          ({'faults': ['refuse']}, 'refused', True),
                          ({'faults': ['unplug']}, 'same command again', True),
                          ({'faults': ['corrupt']}, 'checksum mismatch', True)]:
    pkg, c, err = run(USB, **kw)
    assert err and text in err, (kw, err)
    assert c.valid != touched and (touched or c.flash == bytes(0x80000)), kw
    if touched:                                          # recover with stock from the bootloader
        c.faults.clear()
        stock_pkg = ff.Package(stock)
        ff.upload(stock_pkg, lambda wait: c.connect(1), log=lambda *a, **k: None, settle=0)
        assert c.valid and c.flash[0x4000:0x4000 + stock_pkg.app_size] == stock_pkg.plain

pkg, c, err = run(USB, action=ff.rehearse)
assert err is None and c.valid and not c.boot and c.writes == 0 and c.flash == bytes(0x80000)
for pkg, model in ((older, b'Q6nanoB\0'), (ff.Package(stock), b'Q6nano\0\0')):  # neither fits the other model
    c = Charger(model=model)
    try:
        ff.upload(pkg, c.connect, log=lambda *a, **k: None, settle=0)
        raise AssertionError('accepted the wrong model')
    except ff.Error as e:
        assert 'Nothing was written' in str(e) and not c.boot and c.writes == 0 and c.flash == bytes(0x80000)
for version, text in ((0, 'stock'), (1, 'version 1'), (2, 'version 2')):
    c = Charger()
    c.extension = version
    assert text in ff.Link(c.connect(0)).extension()
print('Package round trip, upload, retry, refusal, interruption, recovery and rehearsal passed')

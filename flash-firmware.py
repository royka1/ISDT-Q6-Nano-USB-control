#!/usr/bin/env python3
"""Pack, check and upload ISDT .fwd firmware over USB HID on Linux and Windows.

  flash-firmware.py info                    read model/version from the charger (read-only)
  flash-firmware.py check FILE.fwd          decrypt and validate a package
  flash-firmware.py pack  IMAGE.bin OUT.fwd build a package from a raw application image
  flash-firmware.py unpack FILE.fwd OUT.bin decrypt a package to a raw application image
  flash-firmware.py rehearse FILE.fwd       enter and leave the bootloader, writing nothing
  flash-firmware.py flash FILE.fwd          upload (asks for confirmation first)

The package format and command order are those of the vendor's ISD Go 1.0.9475
(LoadFirmWareFile, GetFlashHdInfoTab, AppUpdateCmd, EraseAppCmd, WriteAppCmd,
AppCheckSumCmd, RebootToAppCmd). Unlike ISD Go, this refuses other models.
"""
import argparse
import os
from pathlib import Path
import select
import struct
import sys
import time

if os.name == 'nt':
    import ctypes
    from ctypes import wintypes
else:
    import fcntl

M32 = 0xFFFFFFFF
HEADER = struct.Struct('<8I')      # key, checksum, app addr, data addr, app size, data size, baud, baud
STOCK_KEY = 0x19FBF3EE             # any key works; this one makes stock images repack byte for byte
MARKER = 0xAA55CC33                # "application valid"; written by the bootloader, never by the host
BLOCK = 128
HID_ID = 'HID_ID=0003:000028E9:0000028A'


class Error(Exception):
    pass


# ---------------------------------------------------------------- package format
def words(data):
    return struct.unpack(f'<{len(data) // 4}I', data)


def crypt(data, key, state):
    """XOR stream cipher. The same call encrypts and decrypts."""
    out = []
    for w in words(data):
        out.append(w ^ state)
        state = ((state + key) & M32) ^ key
    return struct.pack(f'<{len(out)}I', *out)


class Package:
    def __init__(self, raw):
        if len(raw) < HEADER.size:
            raise Error('File is too short for a .fwd package.')
        (self.key, self.checksum, self.base, self.data_base,
         self.app_size, self.data_size, *_) = HEADER.unpack_from(raw)
        total = self.app_size + self.data_size
        if not self.app_size or self.app_size % BLOCK or total % 4 or HEADER.size + total != len(raw):
            raise Error('Package header does not match the file size. A raw .bin must be packed first.')
        if self.data_size:
            raise Error('Packages with an external data section are not supported.')
        plain = crypt(raw[HEADER.size:], self.key, self.checksum)
        if sum(words(plain)) & M32 != self.checksum:
            raise Error('Package checksum is wrong. The file is damaged or not a .fwd package.')
        self.plain = plain
        self._info()

    def _info(self):
        app = self.plain
        sp, reset = struct.unpack_from('<2I', app)
        end = self.base + self.app_size
        if not (0x1FFF8000 < sp <= 0x20027000 and reset & 1 and self.base <= reset < end):
            raise Error('The image does not start with a valid Cortex-M vector table.')
        at = struct.unpack_from('<I', app, 40)[0] - self.base
        if not 0 <= at <= self.app_size - 28:
            raise Error('The image has no application info table.')
        marker = struct.unpack_from('<I', app, at)[0]
        self.model = app[at + 4:at + 12].rstrip(b'\0').decode('ascii', 'replace')
        self.hardware = tuple(app[at + 12:at + 16])
        self.version = tuple(app[at + 16:at + 20])
        self.erase_base, self.erase_size = struct.unpack_from('<2I', app, at + 20)
        if marker not in (MARKER, M32):
            raise Error('Unexpected application marker.')
        if self.erase_base != self.base or self.app_size > self.erase_size:
            raise Error('The image does not fit the application region it declares.')
        # As in ISD Go: send the marker blank, so an interrupted upload never looks valid.
        self.upload = app[:at] + b'\xff' * 4 + app[at + 4:]

    def describe(self):
        return (f'Model {self.model}, hardware {dots(self.hardware)}, version {dots(self.version)}\n'
                f'Application {self.app_size:,} bytes at {self.base:#x}, '
                f'region {self.erase_base:#x}-{self.erase_base + self.erase_size:#x}\n'
                f'Checksum {self.checksum:#010x} OK')


def pack(image, base=None, key=STOCK_KEY):
    if base is None:  # the Q6nano runs from 0x08000000, the Q6nanoB from 0
        base = 0x08004000 if len(image) > 8 and struct.unpack_from('<I', image, 4)[0] >> 24 == 8 else 0x4000
    image += b'\xff' * (-len(image) % BLOCK)
    checksum = sum(words(image)) & M32
    head = HEADER.pack(key, checksum, base, 0, len(image), 0, 115200, 115200)
    raw = head + crypt(image, key, checksum)
    Package(raw)  # raises if the result would not load
    return raw


def dots(v):
    return '.'.join(map(str, v))


# ---------------------------------------------------------------- SmartLink over HID
def frame(payload):
    body = bytes([0x12, len(payload)]) + payload
    body += bytes([sum(body) & 255])
    return b'\xaa' + body.replace(b'\xaa', b'\xaa\xaa')


class Parser:
    """Same state machine as SmartLink.RxDataProcess. Checks the reply address and checksum."""
    def __init__(self):
        self.sync, self.buf = 0, None

    def feed(self, byte):
        if byte == 0xAA:
            self.sync += 1
            if self.sync & 1:
                return None
        else:
            if self.sync & 1:
                self.buf = b''
            self.sync = 0
        if self.buf is None:
            return None
        self.buf += bytes([byte])
        b = self.buf
        if b[0] != 0x21:
            self.buf = None
        elif len(b) >= 2 and len(b) == b[1] + 3:
            self.buf = None
            if sum(b[:-1]) & 255 == b[-1]:
                return b[2:-1]
        return None


class HidPort:
    def __init__(self, wait=0.0):
        deadline = time.monotonic() + wait
        while True:
            try:
                self.fd = self._open()
                return
            except Error:
                if time.monotonic() >= deadline:
                    raise
                time.sleep(0.25)

    @staticmethod
    def _open():
        found = [p.name for p in Path('/sys/class/hidraw').glob('hidraw*')
                 if HID_ID in (p / 'device/uevent').read_text().split('\n')]
        if len(found) != 1:
            raise Error('No charger found on USB.' if not found else 'More than one charger connected.')
        path = '/dev/' + found[0]
        try:
            fd = os.open(path, os.O_RDWR | os.O_NONBLOCK | os.O_CLOEXEC)
        except OSError as e:
            raise Error(f'Cannot open {path}: {e.strerror}. Install 70-isdt-28e9-028a.rules, see README.md.')
        try:
            fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError:
            os.close(fd)
            raise Error('Another program is using the charger. Close Q6-Control and ISD Go.')
        return fd

    def write(self, report):
        if os.write(self.fd, report) != len(report):
            raise Error('Short USB write.')

    def read(self, timeout):
        if not select.select([self.fd], [], [], max(timeout, 0))[0]:
            return None
        return os.read(self.fd, 64)

    def close(self):
        os.close(self.fd)


if os.name == 'nt':
    kernel32 = ctypes.WinDLL('kernel32', use_last_error=True)
    setupapi = ctypes.WinDLL('setupapi', use_last_error=True)
    hid = ctypes.WinDLL('hid', use_last_error=True)
    HANDLE, DWORD, BOOL, PTR = wintypes.HANDLE, wintypes.DWORD, wintypes.BOOL, ctypes.c_void_p
    INVALID_HANDLE = HANDLE(-1).value
    IO_INCOMPLETE, IO_PENDING, SHARING_VIOLATION = 996, 997, 32

    class Guid(ctypes.Structure):
        _fields_ = [('a', DWORD), ('b', wintypes.WORD), ('c', wintypes.WORD), ('d', ctypes.c_ubyte * 8)]

    class Interface(ctypes.Structure):
        _fields_ = [('size', DWORD), ('guid', Guid), ('flags', DWORD), ('reserved', ctypes.c_size_t)]

    class Overlapped(ctypes.Structure):
        _fields_ = [('internal', ctypes.c_size_t), ('high', ctypes.c_size_t), ('offset', DWORD),
                    ('offset_high', DWORD), ('event', HANDLE)]

    class Caps(ctypes.Structure):
        _fields_ = [('usage', wintypes.USHORT), ('page', wintypes.USHORT), ('input', wintypes.USHORT),
                    ('output', wintypes.USHORT), ('feature', wintypes.USHORT), ('rest', wintypes.USHORT * 27)]

    for function, result, arguments in (
            (kernel32.CreateFileW, HANDLE, (wintypes.LPCWSTR, DWORD, DWORD, PTR, DWORD, DWORD, HANDLE)),
            (kernel32.CreateEventW, HANDLE, (PTR, BOOL, BOOL, wintypes.LPCWSTR)),
            (kernel32.ReadFile, BOOL, (HANDLE, PTR, DWORD, PTR, PTR)),
            (kernel32.WriteFile, BOOL, (HANDLE, PTR, DWORD, PTR, PTR)),
            (kernel32.GetOverlappedResult, BOOL, (HANDLE, PTR, PTR, BOOL)),
            (kernel32.WaitForSingleObject, DWORD, (HANDLE, DWORD)),
            (kernel32.CancelIoEx, BOOL, (HANDLE, PTR)),
            (kernel32.CloseHandle, BOOL, (HANDLE,)),
            (hid.HidD_GetHidGuid, None, (PTR,)),
            (hid.HidD_GetPreparsedData, wintypes.BOOLEAN, (HANDLE, PTR)),
            (hid.HidD_FreePreparsedData, wintypes.BOOLEAN, (PTR,)),
            (hid.HidP_GetCaps, ctypes.c_long, (PTR, PTR)),
            (setupapi.SetupDiGetClassDevsW, HANDLE, (PTR, wintypes.LPCWSTR, HANDLE, DWORD)),
            (setupapi.SetupDiEnumDeviceInterfaces, BOOL, (HANDLE, PTR, PTR, DWORD, PTR)),
            (setupapi.SetupDiGetDeviceInterfaceDetailW, BOOL, (HANDLE, PTR, PTR, DWORD, PTR, PTR)),
            (setupapi.SetupDiDestroyDeviceInfoList, BOOL, (HANDLE,))):
        function.restype, function.argtypes = result, arguments

    def hid_paths():
        """Interface paths of all connected HID devices. Opens none of them."""
        guid = Guid()
        hid.HidD_GetHidGuid(ctypes.byref(guid))
        found = setupapi.SetupDiGetClassDevsW(ctypes.byref(guid), None, None, 0x12)  # present, interfaces
        if found == INVALID_HANDLE:
            raise Error('Windows did not list the HID devices.')
        paths, item = [], Interface(size=ctypes.sizeof(Interface))
        try:
            while setupapi.SetupDiEnumDeviceInterfaces(found, None, ctypes.byref(guid), len(paths),
                                                       ctypes.byref(item)):
                need = DWORD()
                setupapi.SetupDiGetDeviceInterfaceDetailW(found, ctypes.byref(item), None, 0,
                                                          ctypes.byref(need), None)
                detail = ctypes.create_string_buffer(max(need.value, 8))
                struct.pack_into('<I', detail, 0, 8 if ctypes.sizeof(PTR) == 8 else 6)
                ok = setupapi.SetupDiGetDeviceInterfaceDetailW(found, ctypes.byref(item), detail, need, None, None)
                paths.append(detail.raw[4:].decode('utf-16-le').split('\0')[0] if ok else '')
        finally:
            setupapi.SetupDiDestroyDeviceInfoList(found)
        return paths

    class WindowsHidPort(HidPort):
        """Same interface over overlapped I/O. One read stays outstanding between calls."""
        @staticmethod
        def _open():
            found = [p for p in hid_paths() if 'hid#vid_28e9&pid_028a' in p.lower()]
            if len(found) != 1:
                raise Error('No charger found on USB.' if not found else 'More than one charger connected.')
            # Share mode 0: nobody else may talk to the charger meanwhile.
            fd = kernel32.CreateFileW(found[0], 0xC0000000, 0, None, 3, 0x40000000, None)
            if fd == INVALID_HANDLE:
                code = ctypes.get_last_error()
                if code == SHARING_VIOLATION:
                    raise Error('Another program is using the charger. Close Q6-Control and ISD Go.')
                raise Error(f'Cannot open the charger: {ctypes.FormatError(code)}')
            parsed, caps = PTR(), Caps()
            if hid.HidD_GetPreparsedData(fd, ctypes.byref(parsed)):
                hid.HidP_GetCaps(parsed, ctypes.byref(caps))
                hid.HidD_FreePreparsedData(parsed)
            if (caps.page, caps.usage, caps.input, caps.output, caps.feature) != (1, 0, 64, 64, 0):
                kernel32.CloseHandle(fd)
                raise Error('USB report layout does not match the Q6 Nano B.')
            return fd

        def __init__(self, wait=0.0):
            super().__init__(wait)
            self._prepare()

        def _prepare(self):
            self.waiting = False
            self.buffer = ctypes.create_string_buffer(64)
            self.incoming, self.outgoing = (
                Overlapped(event=kernel32.CreateEventW(None, True, False, None)) for _ in range(2))

        def _finish(self, operation, wait):
            count = DWORD()
            if not kernel32.GetOverlappedResult(self.fd, ctypes.byref(operation), ctypes.byref(count), wait):
                raise ctypes.WinError(ctypes.get_last_error())
            return count.value

        def write(self, report):
            if not kernel32.WriteFile(self.fd, report, len(report), None, ctypes.byref(self.outgoing)) \
                    and ctypes.get_last_error() != IO_PENDING:
                raise ctypes.WinError(ctypes.get_last_error())
            if kernel32.WaitForSingleObject(self.outgoing.event, 5000):
                kernel32.CancelIoEx(self.fd, ctypes.byref(self.outgoing))
            if self._finish(self.outgoing, True) != len(report):
                raise Error('Short USB write.')

        def read(self, timeout):
            if not self.waiting:
                if not kernel32.ReadFile(self.fd, self.buffer, 64, None, ctypes.byref(self.incoming)) \
                        and ctypes.get_last_error() != IO_PENDING:
                    raise ctypes.WinError(ctypes.get_last_error())
                self.waiting = True
            if kernel32.WaitForSingleObject(self.incoming.event, int(max(timeout, 0) * 1000 + 0.999)):
                return None
            self.waiting = False
            return self.buffer.raw[:self._finish(self.incoming, False)]

        def close(self):
            if self.waiting:
                # Windows owns the buffer until the cancelled read has really ended.
                kernel32.CancelIoEx(self.fd, ctypes.byref(self.incoming))
                try:
                    self._finish(self.incoming, True)
                except OSError:
                    pass
                self.waiting = False
            for handle in (self.fd, self.incoming.event, self.outgoing.event):
                kernel32.CloseHandle(handle)

    HidPort = WindowsHidPort


class Link:
    def __init__(self, port):
        self.port = port

    def send(self, chunk):
        self.port.write((bytes([1, len(chunk)]) + chunk).ljust(64, b'\0'))

    def drain(self):
        while self.port.read(0) is not None:
            pass

    def receive(self, timeout):
        parser, deadline = Parser(), time.monotonic() + timeout
        while (left := deadline - time.monotonic()) > 0:
            report = self.port.read(left)
            if report and report[0] == 2:
                for byte in report[2:2 + min(report[1], 62)]:
                    if (reply := parser.feed(byte)) is not None:
                        return reply
        return None

    def ask(self, payload, expect, timeout=3.0, tries=2):
        """Single-report command. Retry once on silence, like ISD Go."""
        for _ in range(tries):
            data = frame(payload)
            if len(data) > 62:
                raise Error('Command does not fit one report.')
            self.drain()
            self.send(data)
            reply = self.receive(timeout)
            if reply and reply[0] == expect:
                return reply
            if reply:
                raise Error(f'Unexpected reply {reply.hex()} to command {payload[0]:02x}.')
        raise Error(f'No reply to command {payload[0]:02x}.')

    def write_block(self, addr, block, timeout=3.0):
        payload = b'\xf4\0' + struct.pack('<I', addr) + block
        data = frame(payload)
        chunks = [data[i:i + 62] for i in range(0, len(data), 62)]
        for _ in range(2):
            self.drain()
            for pos in range(3 * len(chunks)):
                self.send(chunks[pos % len(chunks)])
                reply = self.receive(timeout)
                if reply is None:
                    break                        # resend the whole block once
                if reply[0] != 0xF5 or len(reply) < 7:
                    raise Error(f'Unexpected reply {reply.hex()} while writing {addr:#x}.')
                if reply[6] == 0:
                    return
                if reply[6] != 1:
                    raise Error(f'Charger refused the block at {addr:#x} (status {reply[6]}).')
                # Status 1 asks for the next part, or for the block again after the last one.
        raise Error(f'The charger did not confirm the block at {addr:#x}.')

    # commands
    def handshake(self):
        self.ask(b'\0', 0x01)

    def identify(self):
        r = self.ask(b'\xe0', 0xE1)
        if len(r) < 21:
            raise Error('Incomplete device information.')
        return {'model': r[1:9].rstrip(b'\0').decode('ascii', 'replace'), 'hardware': tuple(r[9:13]),
                'bootloader': tuple(r[13:17]), 'version': tuple(r[17:21])}

    def extension(self):
        """Read-only status query of the USB control extension. Stock firmware ignores it."""
        for version, size in ((2, 14), (1, 9)):
            head = b'Q6' + bytes([version])
            self.send(frame(b'\xb6' + head + bytes(size - 4)))
            reply = self.receive(1.0)
            if reply and reply[:4] == b'\xb7' + head:
                return f'version {version}' + ('' if version == 2 else ' (needs key presses, update it)')
        return 'not present (stock firmware)'


def show(dev):
    return (f"Charger {dev['model']}, hardware {dots(dev['hardware'])}, "
            f"bootloader {dots(dev['bootloader'])}, firmware {dots(dev['version'])}")


def matches(pkg, dev):
    # ISD Go's original check: model plus major and minor hardware version.
    if pkg.model != dev['model'] or pkg.hardware[:2] != dev['hardware'][:2]:
        raise Error(f"This package is for {pkg.model} hardware {dots(pkg.hardware)}, but the charger is "
                    f"{dev['model']} hardware {dots(dev['hardware'])}. Nothing was written.")


REFUSALS = {1: 'The charger is busy. Stop the current task.', 2: 'Disconnect the battery.',
            3: 'Disconnect the battery.', 4: 'The charger is still in its self-test. Wait and retry.'}


def enter_bootloader(pkg, connect, log, settle):
    link = Link(connect(0))
    try:
        link.handshake()
        matches(pkg, link.identify())
        log('Entering the bootloader...')
        reply = link.ask(b'\xf0\xac', 0xF1, 5.0)
        status = reply[1] if len(reply) > 1 else 0
        if status in REFUSALS:
            raise Error(REFUSALS[status] + ' Nothing was written.')
    finally:
        link.port.close()
    time.sleep(settle)
    link = Link(connect(20.0))
    try:
        link.handshake()
        dev = link.identify()
        log('In bootloader: ' + show(dev))
        matches(pkg, dev)
        return link
    except BaseException:
        link.port.close()
        raise


def rehearse(pkg, connect, log=print, settle=3.0):
    """Enter the bootloader and leave it again. Erases and writes nothing."""
    link = enter_bootloader(pkg, connect, log, settle)
    try:
        log('Leaving the bootloader...')
        link.ask(b'\xfc\xca', 0xFD, 5.0)
    finally:
        link.port.close()


def upload(pkg, connect, log=print, settle=3.0):
    """connect(wait) returns an open port. Raises Error on any problem."""
    link = enter_bootloader(pkg, connect, log, settle)
    erased = False
    try:
        log('Erasing...')
        erased = True
        reply = link.ask(b'\xf2\0' + struct.pack('<2I', pkg.erase_base, pkg.erase_size), 0xF3, 15.0)
        if len(reply) < 3 or reply[2]:
            raise Error(f'Erase failed ({reply.hex()}).')
        for offset in range(0, pkg.app_size, BLOCK):
            link.write_block(pkg.base + offset, pkg.upload[offset:offset + BLOCK])
            if offset % (BLOCK * 64) == 0 or offset + BLOCK == pkg.app_size:
                log(f'\rWriting {(offset + BLOCK) * 100 // pkg.app_size:3d}%', end='', flush=True)
        log('\nVerifying...')
        total = sum(words(pkg.upload)) & M32
        reply = link.ask(b'\xf6\x35\0' + struct.pack('<3I', pkg.base, pkg.app_size, total), 0xF7, 10.0)
        if len(reply) < 3 or reply[2]:
            raise Error(f'The charger reports a checksum mismatch ({reply.hex()}).')
        log('Verified. Starting the new firmware...')
        link.ask(b'\xfc\xca', 0xFD, 5.0)
    except (Error, OSError) as e:
        if erased:
            raise Error(f'{e}\nThe application is incomplete. Keep the charger powered and run the same '
                        'command again, or flash the stock .fwd.') from e
        raise
    finally:
        link.port.close()


# ---------------------------------------------------------------- command line
def cmd_info(_):
    link = Link(HidPort())
    try:
        link.handshake()
        print(show(link.identify()))
        print('USB control:', link.extension())
    finally:
        link.port.close()


def cmd_check(a):
    print(Package(a.file.read_bytes()).describe())


def cmd_pack(a):
    if a.out.exists():
        raise Error(f'{a.out} already exists. Choose another name.')
    raw = pack(a.image.read_bytes())
    a.out.write_bytes(raw)
    print(Package(raw).describe())
    print(f'Saved {a.out} ({len(raw):,} bytes)')


def cmd_unpack(a):
    if a.out.exists():
        raise Error(f'{a.out} already exists. Choose another name.')
    a.out.write_bytes(Package(a.file.read_bytes()).plain)
    print(f'Saved {a.out}')


def report_after_reboot():
    time.sleep(4)
    link = Link(HidPort(20.0))
    try:
        link.handshake()
        print('Running: ' + show(link.identify()))
        print('USB control:', link.extension())
    finally:
        link.port.close()


def cmd_rehearse(a):
    pkg = Package(a.file.read_bytes())
    print(pkg.describe())
    print('\nThis restarts the charger into its bootloader and back. Nothing is erased or written.')
    if input('Remove the battery and load, then type yes: ').strip().lower() != 'yes':
        raise Error('Cancelled.')
    rehearse(pkg, HidPort)
    report_after_reboot()


def cmd_flash(a):
    pkg = Package(a.file.read_bytes())
    print(pkg.describe())
    print('\nRemove the battery, balance lead and any load. Do not unplug USB or power until this finishes.')
    if input(f'Type {pkg.model} to flash {a.file.name}: ').strip() != pkg.model:
        raise Error('Cancelled. Nothing was written.')
    upload(pkg, HidPort)
    report_after_reboot()


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(required=True)
    sub.add_parser('info').set_defaults(run=cmd_info)
    c = sub.add_parser('check'); c.add_argument('file', type=Path); c.set_defaults(run=cmd_check)
    c = sub.add_parser('pack'); c.add_argument('image', type=Path); c.add_argument('out', type=Path)
    c.set_defaults(run=cmd_pack)
    c = sub.add_parser('unpack'); c.add_argument('file', type=Path); c.add_argument('out', type=Path)
    c.set_defaults(run=cmd_unpack)
    c = sub.add_parser('rehearse'); c.add_argument('file', type=Path); c.set_defaults(run=cmd_rehearse)
    c = sub.add_parser('flash'); c.add_argument('file', type=Path); c.set_defaults(run=cmd_flash)
    a = p.parse_args()
    a.run(a)


if __name__ == '__main__':
    try:
        main()
    except (Error, OSError) as e:
        sys.exit(f'Stopped: {e}')
    except KeyboardInterrupt:
        sys.exit('\nInterrupted.')

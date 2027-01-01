"""Offline test of the Windows USB port in flash-firmware.py. A named pipe stands in for the charger."""
import ctypes
import importlib.util
import os
from pathlib import Path
import threading
import time

spec = importlib.util.spec_from_file_location('flash_firmware', Path(__file__).resolve().parents[1] / 'flash-firmware.py')
ff = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ff)
k = ff.kernel32
k.CreateNamedPipeW.restype = ff.HANDLE


def pair(n):
    name = rf'\\.\pipe\q6-py-{os.getpid()}-{n}'
    far = ff.HANDLE(k.CreateNamedPipeW(name, 3, 6, 1, 4096, 4096, 0, None))
    port = object.__new__(ff.HidPort)
    port.fd = k.CreateFileW(name, 0xC0000000, 0, None, 3, 0x40000000, None)
    assert far.value != ff.INVALID_HANDLE and port.fd != ff.INVALID_HANDLE
    port._prepare()
    return far, port


def put(far, data):
    n = ff.DWORD()
    assert k.WriteFile(far, data, len(data), ctypes.byref(n), None) and n.value == len(data)


def get(far):
    buf, n = ctypes.create_string_buffer(64), ff.DWORD()
    assert k.ReadFile(far, buf, 64, ctypes.byref(n), None)
    return buf.raw[:n.value]


def report(payload):
    body = bytes([0x21, len(payload)]) + payload
    body = b'\xaa' + (body + bytes([sum(body) & 255])).replace(b'\xaa', b'\xaa\xaa')
    return (bytes([2, len(body) + 2]) + body).ljust(64, b'\0')


far, port = pair(1)
t = time.monotonic()
assert port.read(0) is None and port.read(0.2) is None
assert 0.15 < time.monotonic() - t < 1
first, second = report(b'\x01\x91\xee\x01'), report(b'\xf1\0')
put(far, first); put(far, second)                 # the read left over from the timeout gets the first one
assert port.read(1) == first and port.read(1) == second and port.read(0) is None

link = ff.Link(port)
put(far, second)                                  # a stale report must not answer the next command
worker = threading.Thread(target=lambda: (get(far), put(far, first)))
worker.start()
link.handshake()
worker.join()

threading.Timer(0.2, k.CloseHandle, (far,)).start()
try:
    port.read(3)
    raise AssertionError('unplugging went unnoticed')
except OSError:
    pass
port.close()

far, port = pair(2)                               # closing with a read outstanding
port.read(0)
port.close()
k.CloseHandle(far)

paths = ff.hid_paths()
assert paths and all(p.lower().startswith('\\\\?\\hid') for p in paths), paths
print(f'Timeouts, leftover reads, stale replies, unplugging and listing ({len(paths)} HID devices) passed')

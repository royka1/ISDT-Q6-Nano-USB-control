"""Build the patched raw image. Package it with ./flash-firmware.py pack. This script never flashes."""
from pathlib import Path
from hashlib import sha256
from tempfile import TemporaryDirectory
import importlib.util
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
OUT = HERE / "Q6nanoB-remote-lab.bin"
DIGEST = "3c8482ddb3cfd62d24b3ff5d71fd49c3a51c38010a67f82e9d07463fd99e3cd4"
SITES = {"create":(0x1a094,"01f0f8ff"), "dispatch":(0x1da7a,"a77287e7"),
         "keyboard":(0x267b2,"f7f714fa")}

def package(name):
    path = ROOT / "firmware" / name
    if not path.exists():
        sys.exit(f"Missing {path}. Download it from the release page.")
    spec = importlib.util.spec_from_file_location("flash_firmware", ROOT / "flash-firmware.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module.Package(path.read_bytes()).plain

def stock():
    return package("Q6nanoB-v1.2.0.11.fwd")

def patched():
    """The last local build, or else the released package."""
    return OUT.read_bytes() if OUT.exists() else package("Q6nanoB-v1.2.0.11-usb2.fwd")

def build():
    raw = bytearray(stock())
    if sha256(raw).hexdigest() != DIGEST or len(raw) != 0x42d00-0x4000:
        raise ValueError("Wrong firmware image")
    with TemporaryDirectory() as work:
        elf = Path(work)/"patch.elf"
        subprocess.run(["arm-none-eabi-gcc","-mcpu=cortex-m4","-mthumb","-Os","-Wall","-Werror",
                        "-ffreestanding","-fno-builtin","-fno-pie","-nostdlib","-T","layout.ld",
                        "hooks.S","remote.c","-o",elf],cwd=HERE,check=True)
        def section(name):
            dest = Path(work)/name
            subprocess.run(["arm-none-eabi-objcopy","-O","binary","-j","."+name,elf,dest],check=True)
            return dest.read_bytes()
        for name,(addr,before) in SITES.items():
            pos = addr-0x4000
            branch = section(name)
            if raw[pos:pos+4] != bytes.fromhex(before) or len(branch)!=4:
                raise ValueError(f"Unexpected {name} site")
            raw[pos:pos+4] = branch
        raw.extend(section("extension"))
        raw.extend(b"\xff"*(-len(raw)%256))
    return bytes(raw)

if __name__ == "__main__":
    image = build()
    OUT.write_bytes(image)
    print(OUT.name, len(image), sha256(image).hexdigest())

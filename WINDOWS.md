# Windows

The app and the uploader talk to the charger through Windows' own HID driver. No driver install, no Zadig.

> The USB code was tested on Windows 11 by reading from a real charger. That charger was a Q6nano, the first Q6 Nano, which has the same USB interface. Flashing and output control were only tested offline.

## Setup

1. Qt 6 for MSVC, for example with `aqtinstall`:

   ```powershell
   python -m aqt install-qt windows desktop 6.8.3 win64_msvc2022_64 -O C:\Qt --archives qtbase
   ```
2. Build. Needs Visual Studio 2022 or later with C++ and CMake. The script takes the newest Qt 6 in `C:\Qt`. Another Qt folder goes in `-Qt` or `Q6_QT`.

   ```powershell
   .\build-windows.ps1
   ```
3. For the Program lab:

   ```powershell
   python -m venv .venv
   .\.venv\Scripts\python -m pip install unicorn==2.1.2
   ```
4. Put both `.fwd` files from the release page in `firmware`.

## Use

```powershell
.\dist\Q6-Control.exe              # dashboard, also works with the stock firmware
.\dist\Q6-Control.exe --lab        # emulated charger, no USB
.\dist\Q6-Control.exe --lab Q6nano # the same for the first Q6 Nano
python .\flash-firmware.py info    # read-only
```

Before the first flash run `python .\flash-firmware.py rehearse firmware\Q6nanoB-v1.2.0.11.fwd`. It enters the bootloader and leaves it again without writing, which shows whether Windows finds the charger again after the restart.

Only one program can hold the charger. Close ISD Go first.

## Tests

```powershell
python q6\test_flash.py                 # uploader against a simulated charger
python q6\test_winhid.py                # Windows USB port of the uploader
.\dist\Q6-Control.exe --self-test | Out-Host
.\dist\Q6-Control.exe --lab-test  | Out-Host
```

The `--lab-test` option writes `q6-dc-preview.png` to the current folder.

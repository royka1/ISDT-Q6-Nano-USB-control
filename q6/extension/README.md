# Q6 Nano B USB control

A patch for firmware 1.2.0.11 that lets a PC set values, start tasks and switch the output on or off. Nobody has to touch the charger's keys.

| Package | Contents |
|---|---|
| `Q6nanoB-v1.2.0.11-usb2.fwd` | Modified, described here. In use on a charger. Fault cases only tested in emulation |
| `Q6nanoB-v1.2.0.11.fwd` | Stock, as published by ISDT. The way back |

Both are attached to the release. Put them in a folder named `firmware`.

## Upload

Close Q6 Control and ISD Go. Remove the battery, balance lead and load.

```bash
./flash-firmware.py info                                        # read-only
./flash-firmware.py flash firmware/Q6nanoB-v1.2.0.11-usb2.fwd
```

To go back, flash the stock package the same way. The patch leaves the update command `F0 AC` and the bootloader alone, so this works as long as the modified firmware starts and answers USB. If an upload is interrupted, run it again. The validity marker is only sent blank, so the bootloader should not start a partial image. That is inferred from ISD Go's behavior.

If the modified firmware crashes at startup, USB recovery may be impossible and SWD is needed. The chip is an HC32F460, so ST's own tools do not support it. pyOCD lists the target `hc32f460xe` and supports ST-Link. Never mass-erase the chip: the bootloader at `0x0000`-`0x3FFF` is not in any `.fwd` and there is no copy of it. If SWD can read it, save it first.

After changing the patch, run `make -C q6 lab-check`, then pack it under a new name with `./flash-firmware.py pack q6/extension/Q6nanoB-remote-lab.bin firmware/NAME.fwd`.

### Package format

A 32-byte header of eight little-endian uint32 values: key, checksum, application address, data address, application size, data size and two baud rates. The checksum is the 32-bit sum of the plain image's words. Each word is XORed with a state that starts at the checksum and advances as `state = (state + key) ^ key`. The upload sends plain data in 128-byte blocks.

## Use

Run `./Q6-Control` and choose **Control**, or run `./Q6-Control --program`. **Program lab** (`--lab`) opens the same window on an emulated charger without USB.

- **DC Power**: type a voltage (2.0 to 30.0 V) and current limit (0.2 to 5.0 A) and press Enter or **Set**. **Turn on** switches the output on with those values. While it is on, Enter or **Set** changes it live, at 5 V per second.
- **Charge, Discharge, Storage**: choose type, cells, target and current. **Set** stores them without starting. **Start** asks for confirmation, then starts.
- **Turn off** / **Stop** works at any time, also for tasks started on the charger. The charger's own keys keep working.
- The bottom panel shows measured output voltage and current and the input voltage, about twice a second. On a Q6nano it also shows the temperature inside the charger.
- Closing the window while the output is on asks whether to turn it off. If USB is unplugged or the app crashes, the output **stays on**. The firmware has no USB watchdog.
- **History** on the right plots the measured voltage or current over the last minute up to the last 8 hours, in every mode. Shaded areas mark a running task. Point at the line for exact values. The readings are kept only while the window is open. [Example with simulated data](../../q6-history-preview.png).

DC Power needs the balance lead unplugged. The app warns if it already measures 1 V or more at the output.

Without a balance lead the charger cannot balance, check or count the cells of a lithium pack. Its own screen asks for confirmation. The app gives that warning before the start and answers the question only if you accepted it. With a balance lead the charger uses its own cell count. If that differs from yours, nothing starts.

The app covers up to six cells and a subset of the menu, based on [ISDT's battery table](https://www.isdt.co/down/pdf/Q6nano_EN.pdf#page=5). It leaves out ULiHV, nickel charging, storage for nickel or lead-acid, and Destroy. Check settings against the battery label and stay with the charger.

## Q6nano

The first Q6 Nano reports the model `Q6nano`. Its processor is a GigaDevice GD32F103 in a 64-pin package, as marked on the chip of one charger. It is STM32F103-compatible. ISDT compiled both firmware images from the same source code. The routines the patch needs are instruction for instruction the same in both, only placed elsewhere. So `remote.c` is shared, and `targets.py` holds the addresses for each model.

> [!WARNING]
> **Little tested on a real Q6nano.** It runs on one charger (hardware 1.0.0.1, bootloader 1.1.0.0, firmware 1.1.0.12). Done there: uploading the stock package, the rescue key alone and the full patch, entering the update mode with the rescue key, reading values, and switching the empty DC output to 5 V and off again. Not done: an upload after entering with the rescue key, any load, live changes, charging, discharging. If a patched image crashes before it checks the rescue key, SWD is needed. There is no ready-made package.

1. Download [ISDT's firmware](https://www.isdt.co/down/firmwares/q6_nano/Firmware.fwd) and save it as `firmware/Q6nano-v1.1.0.12.fwd`.
2. Build and test it.

   ```bash
   python3 q6/extension/build.py Q6nano
   python3 q6/extension/emulate.py Q6nano
   ```
3. Try it: `./Q6-Control --lab Q6nano`.

Packages of one model are refused by the other.

### Rescue key

Hold **both keys** while plugging in, and the charger enters its update mode and shows "Updating..." instead of starting. From there `flash-firmware.py flash` should be able to write the stock package, even if the rest of the firmware no longer works. An upload that starts from this state has not been tried on a charger yet, all uploads so far started from running firmware. Unplug it and plug it in again without the keys to leave.

Only the patched Q6nano image has this. ISDT documents no such key, and holding the keys did nothing with the stock firmware of one charger. The check runs right after the ports are set up, before the display, USB, the power stage and any code of the USB control. It uses the stock routines, including the one behind the update command `F0 AC`. Both keys must read as pressed 65,535 times in a row, some tens of milliseconds. It changes 36 bytes in all: the call at `0x0801C180`, and 34 bytes of code at `0x0803CD10` in unused filler.

To try the key first, build the stock firmware with nothing but the key, pack it and flash it. This is how it was tried on the first charger.

```bash
python3 q6/extension/build.py Q6nano --rescue-only
python3 q6/extension/test_rescue.py
./flash-firmware.py pack q6/extension/Q6nano-rescue-lab.bin firmware/Q6nano-v1.1.0.12-rescue.fwd
```

It cannot help if the crash comes earlier, or if the bootloader itself is damaged.

The bootloader answers `00` and `E0` just like the firmware. A Q6nano that does not answer `06 00` is in update mode.

The DC output needs the power supply. With USB power alone (4.75 V at the input) the charger refused to start and showed its own message, and the output stayed at 0 V.

| | Q6nanoB | Q6nano |
|---|---|---|
| Firmware | 1.2.0.11 | 1.1.0.12 |
| Processor | HC32F460, Cortex-M4 | GD32F103 (STM32F103-compatible), Cortex-M3 |
| Application region | `0x4000`-`0x78000` | `0x08004000`-`0x0803E800` |
| Patch appended at | `0x42D00` | `0x0803CD80` |
| Create the display task | `0x1A094` | `0x0801C234` |
| Unknown USB command | `0x1DA7A` | `0x08020D7A` |
| Read a key | `0x267B2` | `0x0802681C` |
| Rescue key | none | `0x0801C180`, code at `0x0803CD10` |
| Mailbox | `0x1FFFF000` | `0x20009780` |

The Q6nano image uses SRAM up to `0x2000946C`. The mailbox is in the same 1 KB, so that memory exists in any chip this firmware runs on.

Action 4 exists only here, because the stock query for the current (`E4`) has no direction and stops any tone that is playing. The reply has 14 bytes: `B7 51 36 02 04`, input voltage 5, output voltage 7, signed 32-bit current 9, signed temperature inside the charger in °C 13.

If you need SWD on a Q6nano, the signals are on these pins of the processor: SWDIO 46, SWCLK 49, NRST 7. These follow from the 64-pin STM32F103 pinout. The board edge next to the processor has five unpopulated holes in the outline of a connector. They may be the SWD port, but nobody has measured them. The two round pads next to the screw look like a UART on pins 42 and 43, also not measured.

![Processor of the Q6nano with the SWD pins. The five holes and the two pads marked with a question mark are guesses](board/q6nano-swd-pins.jpg)

More photos of the board: [processor side](board/q6nano-front.jpg), [processor without the sticker](board/q6nano-processor.jpg), [the holes from the heat sink side](board/q6nano-back-holes.jpg).

Whether the chip is read-protected is unknown. Check that first and save the whole flash if it can be read. **Do not remove a read protection: that erases the chip.** ISDT's `.fwd` holds only the application. The bootloader at `0x08000000`-`0x08003FFF` and the data from `0x0803E800` on are not in it, so it cannot restore an erased chip on its own.

## How it works

Addresses in this section are those of the Q6nanoB.


`build.py` changes three four-byte instructions in the stock image and appends the code from `remote.c` at `0x42D00`, inside the application region `0x4000`-`0x78000`.

| Site | Original role | Now also |
|---|---|---|
| `0x1A094` | Create the display task | Clears a 64-byte mailbox at `0x1FFFF000`, in SRAM the stock image never uses |
| `0x1DA7A` | Unknown USB command | Answers the messages below, files a request in the mailbox |
| `0x267B2` | Read a key | Carries out the request in the display task |

Everything goes through the stock routines that the menus use, so the charger's own checks, limits, error pages and saved settings stay in force. The firmware checks all values itself. It does not act during start-up, self-test, calibration, factory pages or a lasting fault. Turning off works on every page. A request not carried out within 2 seconds expires, except Off.

### Messages

Offsets are decimal within a SmartLink payload. 16-bit fields are little-endian, in mV and mA.

Request, 14 bytes: `B6 51 36 02`, action 4, sequence 5, mode 6, chemistry 7, cells 8, on 9, current 10, voltage 12.

| Action | Meaning |
|---|---|
| 0 | Status |
| 1 | Set. Modes 0, 1, 2 are charge, discharge, storage. Mode 3 is DC with chemistry and cells 0. With `on` = 1 it also starts. While DC is on it changes the live values |
| 2 | Accept the charger's question about the missing balance lead. Send the same values |
| 3 | Off |
| `40`-`46` hex | Read the program table for chemistry 0 to 6 |

A command is new if its sequence differs from the last one. Use the reported sequence plus 1.

Reply, 29 bytes: `B7 51 36 02`, action 4, sequence 5, result 6, page 7, subpage 8, running 9, stock request byte 10 (2 = question open), task mode 11, chemistry 12, cells 13, current 14, voltage 16, DC on 18, DC current 19, DC voltage 21, page can be left 23, display state 24, no balance lead 25, BattGo battery 26, cells counted 27, live change in progress 28.

Results: 0 none, 1 waiting, 2 done, 3 invalid values, 4 busy, 5 wrong screen, 6 the charger changed the settings, 7 expired. Done means the charger accepted the request. Whether it runs is in bytes 9 and 18.

Table reply, 23 bytes: action echoed at 4, saved chemistry 5, saved cells 6, then target and current for charge at 7, discharge at 11 and storage at 15, DC voltage 19, DC current 21.

## Tests

`make -C q6 lab-check` builds and tests everything and needs Arm GNU GCC, Python 3 and Unicorn 2.1.2. Set `Q6_PYTHON` to choose an interpreter. `make -C q6 flash-check` tests the uploader.

- `emulate.py` cold-boots the whole image and runs the charger's real display task and USB code. The power stage, clock and display bus are simulated. `--screens DIR` saves pictures of the display.
- `test_remote.py` covers every value limit, DC on and off from all pages, live changes, battery starts with and without a balance lead, late and repeated requests, failed starts, stack use, and random key sessions that must match the stock image exactly.
- `test_rescue.py` boots the Q6nano image with real key levels. Without both keys, every hardware access and all memory must match the image without the rescue key. With both keys it must reach the update mode, also with crashes and junk placed in later code.
- `emulate.py` and `test_remote.py` take the model as an optional first argument, for example `emulate.py Q6nano`. Without it they use the Q6nanoB.
- `./Q6-Control --lab-test` clicks through the real window against the emulated charger.

Not covered: the real power stage and its reaction to live changes, the bootloader, real BattGo batteries and long-term behavior.

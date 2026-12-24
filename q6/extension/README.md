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
- The bottom panel shows measured output voltage and current and the input voltage, about twice a second.
- Closing the window while the output is on asks whether to turn it off. If USB is unplugged or the app crashes, the output **stays on**. The firmware has no USB watchdog.

DC Power needs the balance lead unplugged. The app warns if it already measures 1 V or more at the output.

Without a balance lead the charger cannot balance, check or count the cells of a lithium pack. Its own screen asks for confirmation. The app gives that warning before the start and answers the question only if you accepted it. With a balance lead the charger uses its own cell count. If that differs from yours, nothing starts.

The app covers up to six cells and a subset of the menu, based on [ISDT's battery table](https://www.isdt.co/down/pdf/Q6nano_EN.pdf#page=5). It leaves out ULiHV, nickel charging, storage for nickel or lead-acid, and Destroy. Check settings against the battery label and stay with the charger.

## How it works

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
- `./Q6-Control --lab-test` clicks through the real window against the emulated charger.

Not covered: the real power stage and its reaction to live changes, the bootloader, real BattGo batteries and long-term behavior.

# Q6 Control

Native desktop app for the ISDT Q6 Nano B running firmware 1.2.0.11 and the first Q6 Nano (model `Q6nano`) running firmware 1.1.0.12. It connects directly to USB HID device `28e9:028a`. Close ISD Go and any other charger tools first. Use your normal desktop account.

```bash
./Q6-Control --check
./Q6-Control
```

The check queries the model, version and one set of readings, then exits. If USB access fails, see [USB access](../README.md#install). The app needs access to a single matching `/dev/hidraw*` device. The monitoring dashboard uses neither Wine nor the firmware files at runtime.

For an offline tour run `./Q6-Control --demo`. The demo never opens USB. [View the demo screenshot](../q6-preview.png).

## Control over USB

With the [modified firmware](extension/README.md#upload) installed, choose **Control** in the dashboard or run `./Q6-Control --program`. Set DC voltage and current, turn the output on and off, and start or stop battery programs without touching the charger. The dashboard disconnects while that window is open, since only one can use USB. **Program lab** (`--lab`) is the same window on an emulated charger. See [how to use it](extension/README.md#use) and the [DC Power preview](../q6-dc-preview.png).

## What the stock firmware controls do

- The dashboard samples output voltage, signed current, input voltage and elapsed task time once a second. Power is the magnitude of voltage times current. Switch the graph between voltage and current to see the last two minutes.
- **Read cells** refreshes the six balance channels. The time below the bars shows when the snapshot was taken. The spread uses only nonzero channels.
- **Pause** suspends polling. **Disconnect** closes USB. Neither stops a task on the charger.
- **Export CSV** saves up to 86,400 recent samples with UTC timestamps. Only snapshot rows include cell readings. Export before reconnecting or exiting to keep the data.
- **Rename** and **Restart** both trigger a reboot. End any task on the charger and remove the battery, balance cable and load before confirming. The app checks fresh readings for signs of a connected battery or active output. Zero readings alone cannot establish that the charger is idle. If an acknowledgement is missing, verify the result on the device before retrying. Reconnect after it boots. A name change leaves the USB model ID unchanged.

On a Q6nano the dashboard shows output and input voltage. Current and cells share one query on that model, `E4`. The dashboard sends it every five seconds and keeps showing the last current in between. According to the firmware, `E4` also cuts off a tone that is playing, so an alarm may sound shorter than usual. There is no task time, and **Rename** and **Restart** are off.

**The dashboard itself cannot select chemistry, set current or start and stop tasks.** Use the Control window or the charger's keys. No ordinary charging controls were identified in the stock firmware's USB dispatcher. The apparent mode and setpoint handler at `0x1D88E` feeds the factory aging test at `0x209AC`. The app excludes factory tests, calibration and firmware updates.

The readings and commands were inferred from firmware and tested with simulated replies. Compare readings against the charger display before relying on them.

## Build and test

From the repository's top directory, run `make -C q6 check` with a C++20 compiler, Qt 6 Widgets development files, Linux HID headers, pkg-config and Make. This builds `Q6-Control` and runs the offline tests. They cover framing, checksums, identity checks, decoding, CSV, disconnects, simulated acknowledgements and blocking a restart with cell voltage present. A Linux socket pair exercises the same nonblocking I/O loop as USB. Device discovery and HID ioctls require real hardware.

## Firmware reference

The stock image is 257,280 bytes, SHA-256 `3c8482ddb3cfd62d24b3ff5d71fd49c3a51c38010a67f82e9d07463fd99e3cd4`.

| Setting | Value |
|---|---|
| Format | Raw binary |
| Language | `ARM:LE:32:Cortex` |
| Base address | `0x00004000` |
| Initial stack pointer | `0x1FFFCC68` |
| Reset handler | `0x00042330` (Thumb vector `0x00042331`) |
| USB dispatcher | `0x0001D8D6` (file offset `0x198D6`, called at `0x1DAD6`) |

The SmartLink writer and reader are at `0x1BD5E` and `0x1BDC2`. Each 64-byte HID report carries a report ID and length. Request ID 1 excludes the two header bytes from the length. Reply ID 2 includes them. SmartLink uses an AA delimiter, address 12 outbound or 21 inbound in hex, payload length, payload and an additive 8-bit checksum. AA bytes after the delimiter are doubled.

| Request in hex | Response in hex | Firmware routine | Use |
|---|---|---|---|
| 00 | 01 91 EE 01 | `0x1E080` | Handshake |
| E0 | E1 | `0x1E130` | Model and firmware |
| DE 00 / DE 01 | DF 00 / DF 01 | `0x1D87E`, `0x26E94` | Task and output readings |
| 06 00 | 07 | `0x1D798` | Input voltage in mV at offset 6. Silent. Any other second byte starts the factory test |
| E4 | E5 | `0x1E1FA` | Balance and input snapshot. Requests a silent tone, which stops any other |
| FE | FF | `0x1E8AE` | Not used: also returns the input voltage, but switches to a factory mode |
| C0 | C1 00 | `0x1E646`, `0x1FC8E` | Name with reserved prefixes filtered |
| FC CA | FD | `0x1E7F2`, `0x1E81A` | Restart |

The Q6nano answers `00` with `01 90 EE 01`. It ignores `DE`. Its reply to `06 00` also holds the output voltage at offset 8. Its reply to `E4` is 26 bytes: input voltage 2, current without direction 4, output voltage 8, cells from 14.

The Q6nano also answers `22` plus four bytes (`0x0801CEB4`), but **this is not a plain query**. It puts the charger in a manual test mode, where the four bytes switch the power stage. The mode stays until a restart (`FC CA`). The app does not use it. The reply is `23` and 36 bytes. Offsets in those 36 bytes: flags 0, input voltage 4, raw voltage reference 6, internal supply in mV 14, two more measurements 20 and 24, temperature in °C 28, one status bit 30. Tried without a battery and with four zero bytes: it read 32 °C, the output stayed at 0 V, and the restart brought the charger back.

To inspect the dispatch table, run

```bash
./flash-firmware.py unpack firmware/Q6nanoB-v1.2.0.11.fwd stock.bin
arm-none-eabi-objdump -b binary -marm -Mforce-thumb -D --adjust-vma=0x4000 \
  --start-address=0x1d8d6 --stop-address=0x1dade stock.bin
```

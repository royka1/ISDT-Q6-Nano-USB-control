# ISDT Q6 Nano USB control

Control an ISDT Q6 Nano charger from a Linux PC over USB: set voltage and current, switch the DC output on and off, and start or stop battery programs without touching its keys.

It consists of a small patch for the charger's firmware, a desktop app and a firmware uploader for Linux.

![DC Power control](q6-dc-preview.png)

> [!WARNING]
> This is unofficial and not affiliated with ISDT. **Use it at your own risk.** Flashing modified firmware can leave the charger unusable, and lithium batteries can catch fire. Stay with the charger while it runs. If USB is unplugged or the app crashes, **the output stays on**.

## Supported hardware

Only model `Q6nanoB` (sold as Q6 Nano) with firmware 1.2.0.11. The uploader refuses other models and the app refuses other versions. So far it has been used on one charger, with hardware 1.0.0.2 and bootloader 1.0.0.1.

The first Q6 Nano, model `Q6nano` with firmware 1.1.0.12, has a different processor. The dashboard works with its stock firmware. A port of the patch passes the same tests in the emulator and runs on one charger. There it has only switched the DC output **without a load**. Loads and batteries are untested. See [Q6nano](q6/extension/README.md#q6nano). `./flash-firmware.py info` shows which model you have.

## Install

On Windows follow [WINDOWS.md](WINDOWS.md) instead.

1. Install the build tools: a C++20 compiler, Make, pkg-config, Qt 6 Widgets development files and Python 3.
   - Debian, Ubuntu: `sudo apt install g++ make pkg-config qt6-base-dev python3`
   - Fedora: `sudo dnf install gcc-c++ make pkgconf qt6-qtbase-devel python3`
   - openSUSE: `sudo zypper install gcc-c++ make pkgconf qt6-widgets-devel python3`
2. Get the code and build the app.

   ```bash
   git clone https://github.com/royka1/ISDT-Q6-Nano-USB-control.git
   cd ISDT-Q6-Nano-USB-control
   make -C q6
   ```
3. Allow your desktop user to access the charger, then reconnect its USB cable.

   ```bash
   sudo cp 70-isdt-28e9-028a.rules /etc/udev/rules.d/
   sudo udevadm control --reload
   ```
4. Download both `.fwd` files from the [release page](https://github.com/royka1/ISDT-Q6-Nano-USB-control/releases) into a folder named `firmware`.
5. Remove the battery, balance lead and any load. Check the connection, then flash.

   ```bash
   ./flash-firmware.py info
   ./flash-firmware.py flash firmware/Q6nanoB-v1.2.0.11-usb2.fwd
   ```

   To go back to the stock firmware, flash `firmware/Q6nanoB-v1.2.0.11.fwd` the same way. This works as long as the charger still starts and answers over USB. Read [Upload](q6/extension/README.md#upload) for what can go wrong.
6. Run `./Q6-Control` and choose **Control**. For the first try, connect nothing to the output and check it with a multimeter.

## What it does

- **DC Power**: type a voltage (2 to 30 V) and current limit (0.2 to 5 A) and press Enter. A running output follows without switching off.
- **Charge, Discharge, Storage**: set battery type, cells, target voltage and current, then start or stop.
- **Live readings**: output voltage and current, input voltage, cell voltages, a graph and CSV export. The dashboard also works with the stock firmware.
- **Program lab**: try everything on an emulated charger, without USB. Needs the firmware files from step 4 and `pip install unicorn==2.1.2`.

![Dashboard with simulated data](q6-preview.png)

## Demo DC power

https://drive.google.com/file/d/1w0hhp--6h-EbkMdUV2ru16Z4mww7Hp_N

## Documentation

- [App guide and stock USB messages](q6/README.md)
- [Firmware patch, protocol and tests](q6/extension/README.md)

## Firmware and credits

The firmware belongs to ISDT. It is not part of this repository's source and is only attached to releases. The stock file is identical to [ISDT's own download](https://www.isdt.co/down/firmwares/Q6NanoB/Firmware.fwd) at the time of release. The modified file is that same image plus the patch in `q6/extension`.

[Open-ISDT-Firmware-Uploader](https://github.com/noXi89/Open-ISDT-Firmware-Uploader) helped in understanding the upload protocol.

## License

The code in this repository is available under the [MIT License](LICENSE). That does not cover ISDT's firmware, including the parts of it in the modified `.fwd` file.

# The Wi-Fi chip's firmware

`network_adapter_esp32c6-<version>.bin` is Espressif's
[ESP-Hosted](https://github.com/espressif/esp-hosted-mcu) firmware for the chip that
gives a P4 board its Wi-Fi, exactly as ESPHome builds and publishes it
([esphome/esp-hosted-firmware](https://github.com/esphome/esp-hosted-firmware), Apache-2.0). It is
copied here so a build needs no download, and checked by its SHA-256 at every build.

The P4 board's firmware carries it (`boards/waveshare-p4-lcd-4c.yaml`, `update: platform: esp32_hosted`). At every
start the Skyscope asks the C6 which version it runs, and if that is not this one it installs this one over the SDIO
link between the two chips, saying **Updating the Wi-Fi chip** on the glass, then restarts. So the C6 runs what this
firmware was built for, whatever the board came with.

`network_adapter_esp32c5-<version>.bin`, for the dual-band NANO's ESP32-C5, is the same firmware but
**not** ESPHome's file. See the next part before touching it.

## The C5's is built here

The firmware has the place of the chip's partition table built in. Waveshare's C5 has its table at
0xc000; ESPHome's C5 firmware looks at 0x8000 from ESP-Hosted 3 on. Installed on the NANO, it
reports success and then never starts again: no Wi-Fi, and no way back but a serial line to the C5
([esphome/esp-hosted-firmware#34](https://github.com/esphome/esp-hosted-firmware/issues/34)).

So `tools/build_c5_firmware.sh` builds it by ESPHome's own recipe, with the table where the chip has
it (`c5-partitions.csv`, read from a chip). `tools/c5_table.py` reads the place back out of a
finished file; `make firmware` and `make test` refuse a C5 file that looks anywhere but 0xc000.
ESPHome warns about the C5 at every build and every update from 2.x whatever the file: with this
one, there is nothing to do about it.

## A new version

It must be the version ESPHome builds the P4's side of the link with (ESPHome pins
`espressif/esp_hosted`; `make firmware` refuses a board whose file names another). When
`ESPHOME_VERSION` moves and that version with it:

1. Find the new version in ESPHome's manifest,
   https://esphome.github.io/esp-hosted-firmware/manifest/esp32c6.json with its URL and SHA-256.
2. Download it here as `network_adapter_esp32c6-<version>.bin`, check its SHA-256 against the
   manifest's, and remove the old one.
3. Build the C5's with `tools/build_c5_firmware.sh <version> <an empty folder>`, in the ESP-IDF that
   ESPHome's release of that version was built with, and copy it here in place of the old one.
4. Put the new names and SHA-256s in the boards' `update:` blocks.
5. Try the C5's on a dual-band NANO with the wires below in place before it is released.

## A C6 that cannot take the update

The update needs the C6 to run some ESP-Hosted already, as it does from Waveshare. If it runs something else, or an
interrupted install left it with nothing, write this image to it directly with a USB-serial adapter (3.3 V):

1. Join the adapter's ground, RX and TX to the board's C6 serial connector (`J4` on the schematic, the C6's own TX and
   RX, `C6_U0TXD` and `C6_U0RXD`; the adapter's RX to the C6's TX).
2. Hold the C6's boot button (`Key4`, on the C6's GPIO9) while the board powers up, so the C6 starts in its download
   mode.
3. This image is the C6's application only, with no bootloader or partition table, so it cannot be written on its own
   to an empty C6. Build ESP-Hosted's `slave` project at this version for the `esp32c6` with ESP-IDF instead and flash
   it whole (`idf.py -p <the adapter's port> flash`), as ESP-Hosted's own instructions say. The Skyscope keeps it up to
   date from then on.

The connector and button are as read from Waveshare's schematic of the 3.4C and 4C
(https://files.waveshare.com/wiki/ESP32-P4-WIFI6-Touch-LCD-XC/ESP32-P4-WIFI6-Touch-LCD-XC-Schematic.pdf), not yet
tried on a board.

## A C5 that no longer starts

The P4 can be the serial adapter, with three jumper wires between the NANO's two headers (USB at the
top; odd pins on the left of each): left 13 (GPIO20) to right 22 (`C5_U0TXD`), left 15 (GPIO21) to
right 20 (`C5_U0RXD`), left 16 (GPIO22) to right 24 (`C5_BOOT`). Left 17, next to them, is 3.3 V:
count twice.

The P4 then needs a small firmware that holds GPIO22 low while it lets the C5 out of reset (GPIO54,
low and high again), and passes bytes between its USB serial port (UART0, GPIO37 and 38) and GPIO21
and 20, at 115200 baud. With it running, `esptool --chip esp32c5 --before no-reset --after no-reset`
talks to the C5.

An update leaves the firmware before it in the C5's other slot. `read-flash 0x16000 0x2000` reads
which is chosen: two records, 0x1000 apart, the higher number the one that starts. Erasing that one
(`erase-region 0x17000 0x1000` for the second) starts the other again. This brought one back on
2026-12-26.

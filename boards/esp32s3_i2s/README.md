# esp32s3_i2s (ESP32-S3-DevKitC-1 with an I2S microphone)

A generic ESP32-S3 reference board for the Texzel firmware: Espressif's DevKitC-1 (`esp32s3_devkitc/esp32s3/procpu` in Zephyr), an I2S MEMS
microphone and a microSD module on SPI2. This is a general board shape for an ESP32-S3 build.
Build: `tools/mfb esp32s3_i2s` (second west workspace, `docs/building.md`).

## Wiring

| Part | Pin |
|---|---|
| Microphone SCK | GPIO4 |
| Microphone WS | GPIO5 |
| Microphone SD | GPIO6 |
| Microphone L/R | GND (left slot) |
| Card CS, MOSI, SCLK, MISO | GPIO10, 11, 12, 13 |
| Button | BOOT (GPIO0) |

The pins avoid GPIO26 to 37 (flash and the octal PSRAM of the N8R8 module), 19 and 20 (USB) and 43 and 44 (console). The chip select is a
plain GPIO: the board's own SPI2 pin group would hand GPIO10 to the controller's CS signal.

## What it uses

* The DMIC driver of this module (`drivers/dmic`, `dts/bindings/audio/texzel,esp32-i2s-dmic.yaml`). The overlay overrides the compatible of
  the controller `i2s0`, so the stock I2S driver does not take it, and sets `dmic0`.
* A 24 bit microphone (INMP441, ICS-43434 class) in a 32 bit slot: the driver reads 32 bit words and keeps the top 16 bits. 16 kHz mono,
  20 ms blocks, 1280 bytes of DMA per block.
* The card as the generic disk backend (`zephyr,sdhc-spi-slot`, disk `SD`), as on the XIAO.
* No battery sensing, no card detect line and no motion sensor, so the capability record says so (`capability.c`).

## Status

* Image builds: 438060 bytes of the 8 MB flash (5.2 percent). Audio path tested on native_sim with recorded DMA data
  (`tests/zephyr/dmic`), register writes compared with ESP-IDF's (`tests/driver`).
* Waiting on hardware: the microphone really clocking and its data reaching the card, the DMA interrupt keeping up (no samples lost
  between buffers), the Bluetooth relay session, the card, current in sleep (`drivers/dmic/README.md`, power mapping).
* `CONFIG_PM=y` with the light sleep lock held by the microphone's run and by the radio, and Opus built for Xtensa from the module's sources
  (`docs/building.md`, "ESP32-S3 power management and Opus"). Waiting on hardware: the current with `CONFIG_PM` on and off, the Opus encode time per frame
  (benchmark `opus.encode_us`, `opus.cpu_pct`; pass: p95 well under the 20,000 us frame time, CPU under 50 percent, proposed), and whether the radio
  survives light sleep with `CONFIG_MF_PM_LOCK_RADIO=n`.

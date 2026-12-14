# esp32s3_pdm (ESP32-S3-DevKitM-1 with a PDM microphone)

The second generic ESP32-S3 reference board: Espressif's DevKitM-1 (`esp32s3_devkitm/esp32s3/procpu` in Zephyr, an ESP32-S3-MINI-1 module),
a PDM MEMS microphone and a microSD module on SPI2. Build: `tools/mfb esp32s3_pdm` (second west workspace, `docs/building.md`).

## Wiring

| Part | Pin |
|---|---|
| Microphone CLK (the receiver's clock output) | GPIO5 |
| Microphone DATA | GPIO6 |
| Microphone SELECT | GND (left slot) |
| Card CS, MOSI, SCLK, MISO | GPIO10, 11, 12, 13 |
| Button | BOOT (GPIO0) |

## What it uses

* The DMIC driver of this module in PDM mode. The receiver's hardware filter turns the bit stream into 16 bit samples, so a 20 ms block at
  16 kHz is 640 bytes of DMA. The PDM clock is 1.024 MHz (64 times the rate), inside the 1 to 3.5 MHz the application asks for. A
  microphone that needs more than 2 MHz at 16 kHz takes `pdm-downsample = <16>` (2.048 MHz).
* The card as the generic disk backend, as on the XIAO and the I2S board.
* No battery sensing, no card detect line and no motion sensor (`capability.c`).

## Status

* Image builds, 438048 bytes of the 8 MB flash. Audio path tested on native_sim with recorded DMA data (`tests/zephyr/dmic`), register writes compared with
  ESP-IDF's (`tests/driver`), the PDM cases among them.
* Waiting on hardware: the microphone starting up (the application drops the first 100 ms), the DMA interrupt keeping up, the Bluetooth
  relay session, the card, current in sleep.
* `CONFIG_PM=y` with the light sleep lock held by the microphone's run and by the radio, and Opus built for Xtensa from the module's sources
  (`docs/building.md`, "ESP32-S3 power management and Opus"); the image is 593120 bytes of flash and 293528 bytes (90 percent) of the data RAM. Waiting on
  hardware: the current with `CONFIG_PM` on and off, the Opus encode time per frame (benchmark `opus.encode_us`, `opus.cpu_pct`; pass: p95 well under
  the 20,000 us frame time, CPU under 50 percent, proposed), and whether the radio survives light sleep with `CONFIG_MF_PM_LOCK_RADIO=n`.
* The PDM recordings used by the test are built from the shared speech recording in the format the receiver writes, not captured on a
  board (`tests/fixtures/audio/make_dma_fixtures.py`).

# The CV1 bootloader

The CV1 keeps the bootloader that Omi ships. Texzel never replaces it (`docs/stock-bootloaders.md`). It sits in the first 64 KB of the application core's flash, from address 0 to 0x10000. Over the air updates replace only the application image and the network core image. They never touch this region.

## What the factory bootloader does

Original CV1 pendants ship with the factory bootloader of firmware 3.0.21. Omi's own reports (issues 24100 and 23940, pull requests 26196 and 26199 of BasedHardware/omi) say:

* It can reject a newer image that it does not know how to install. The upload finishes, the pendant restarts and comes back on its old version. Nothing is lost.
* The relay sees this as an update that was uploaded and not installed. Do not retry it: the same image fails the same way.
* It can read the second slot wrongly when the SD card was left powered, because the card and the NOR flash share SPI3. Only a check on a board settles this risk.

The CV1 has no USB or Bluetooth recovery. A bad update that leaves no image needs a probe and an open case.

## The partition map

The partition map is static (`boards/omi_cv1/sysbuild/pm_static_stock.yml`). The first six partitions must not move, because the installed bootloader reads them. The end of the application's flash follows the layout Omi pinned for the CV1 (their `tools/cv1/pinned-partitions.yml`):

| Region | Address | Size | Use |
| --- | --- | --- | --- |
| `app` | 0x10200 to 0xf6000 | 0xe5e00 | the application |
| `littlefs_storage` | 0xf6000 to 0xfc000 | 24 KB | Omi's file system. Texzel does not use it and keeps it free |
| `settings_storage` | 0xfc000 to 0xfe000 | 8 KB | Zephyr settings over NVS, the recording rules |
| `EMPTY_0` | 0xfe000 to 0x100000 | 8 KB | nothing, as Omi leaves it |

An image of more than 0xe5e00 bytes (943 KB) is refused by the build. The bootloader would take up to 0xf0000, so a relay must not upload an image that the build did not make.

The bootloader does not tell the application who it is. Omi reports the SHA-256 of the first 64 KB over Bluetooth (characteristic `19B10043` of firmware 3.0.25 and later). Texzel does not use it.

Never provision a customer pendant with a debug key of the network core secure boot (`docs/signing.md`).

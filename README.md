<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/brand/readme-header-dark.png">
    <img alt="Texzel" src="docs/brand/readme-header-light.png" width="420">
  </picture>
</p>

<h1 align="center">Open firmware for wearable voice recorders</h1>

<p align="center">Starts when someone speaks, keeps the audio on the recorder, and sends it to your own server.</p>

<p align="center">
  <a href="https://texzel.com">Website</a> &nbsp;&nbsp;
  <a href="https://texzel.com/devices/">Devices</a> &nbsp;&nbsp;
  <a href="docs/building.md">Build</a> &nbsp;&nbsp;
  <a href="https://texzel.com/docs/">Docs</a>
</p>

> [!WARNING]
> This firmware passes its tests on a computer, but it has not run on a real board yet. Flash it only if you can recover the board yourself. Changing the firmware can also end your warranty.

## Supported recorders

<table>
  <tr>
    <td align="center" width="25%"><a href="https://texzel.com/devices/omi-cv1/"><img alt="Omi CV1" src="docs/devices/omi-cv1.jpg"></a><br>Omi CV1</td>
    <td align="center" width="25%"><a href="https://texzel.com/devices/omi-devkit-2/"><img alt="Omi DevKit 2" src="docs/devices/omi-devkit-2.jpg"></a><br>Omi DevKit 2</td>
    <td align="center" width="25%"><a href="https://texzel.com/devices/respeaker-clip/"><img alt="reSpeaker Clip" src="docs/devices/respeaker-clip.jpg"></a><br>reSpeaker Clip</td>
    <td align="center" width="25%"><a href="https://texzel.com/devices/xiao-esp32s3-sense/"><img alt="XIAO ESP32S3 Sense" src="docs/devices/xiao-esp32s3-sense.jpg"></a><br>XIAO ESP32S3 Sense</td>
  </tr>
</table>

| Recorder | Chip | Build | Install |
|---|---|---|---|
| [Omi CV1](https://texzel.com/devices/omi-cv1/) | nRF5340 | `tools/mfb cv1` | Bluetooth |
| [Omi DevKit 2](https://texzel.com/devices/omi-devkit-2/) | nRF52840 | `tools/mfb dk2` | Copy a file over USB |
| Omi DevKit 1 | nRF52840 | `tools/mfb dk1` | Copy a file over USB |
| [reSpeaker Clip](https://texzel.com/devices/respeaker-clip/) | nRF5340 | `tools/mfb clip` | Bluetooth or USB |
| [XIAO ESP32S3 Sense](https://texzel.com/devices/xiao-esp32s3-sense/) | ESP32-S3 | `tools/mfb esp32s3` | USB |

Read the page of your recorder before you install. It covers the way back to the maker's firmware, and the cases where there is none.

## What it does

| | |
|---|---|
| Speech detection | Learns the noise around you and starts a recording when someone speaks |
| Pre-roll | Keeps the 3 seconds before the first word |
| Offline storage | Saves Opus audio on the recorder until your server confirms that it has it |
| Encryption | Encrypts saved audio for your server once you pair them. The XIAO ESP32S3 Sense does not have this |
| Bluetooth | Accepts encrypted connections only. Commands must be signed by your server |
| Transfer | Sends in chunks with a checksum, and carries on after a lost connection |
| Memos | Records a short note from the button and sends it at once |
| Full storage | Stops recording and keeps the old audio |
| Safe mode | After repeated crashes, starts with only what you need to repair it from your phone |

## Build

You need a C compiler, CMake 3.20 or newer, and Ninja. This builds the shared code and runs its tests on your computer:

```
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

An image for a recorder also needs the nRF Connect SDK, or Zephyr for the ESP32-S3. [Building and testing](docs/building.md) has the setup. After that, one command builds one image:

```
tools/mfb dk2
```

## How it is built

The recording logic is plain C in `core/` and knows nothing about the hardware. It reaches the microphone, storage and Bluetooth through small interfaces in `hal/`, so the same code runs on every recorder and in the tests. `boards/` holds what differs for each one.

To add a recorder, start from the directory of the closest one. [Help add a device](https://texzel.com/help-add-devices/) explains what is needed.

## Documentation

| | |
|---|---|
| [Building and testing](docs/building.md) | Toolchains, images and simulation |
| [Updates over Bluetooth](docs/ota-ble.md) | How an update reaches the recorder and is checked |
| [Signing](docs/signing.md) | Which keys sign an image |
| [Safe mode](docs/safe-mode.md) | What counts as a crash, and how the recorder recovers |
| [Bootloaders](docs/stock-bootloaders.md) | What each recorder's own bootloader accepts |

<!-- k0:licence:start -->
## Licence

Texzel firmware is licensed under the **Apache License 2.0** (see [LICENSE](LICENSE)). No commercial licence is needed.

* Contributions are welcome. See [CONTRIBUTING.md](CONTRIBUTING.md).
* The name Texzel and the logo are not open licensed. See [TRADEMARKS.md](TRADEMARKS.md).
* Upstream notices are in [NOTICE](NOTICE). Third party notices are in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). The full list of credits is in [CREDITS.md](CREDITS.md).

**Licence of each file (REUSE note).** Unless a file says otherwise, each file is `SPDX-License-Identifier: Apache-2.0` and `SPDX-FileCopyrightText: 2026 Sajid Ahamed`. The driver sources keep the SPDX line that they already carry. The patches in `patches/` change Apache-2.0 files of Zephyr, MCUboot and hal_espressif, and stay under the licence of the file they change. `tests/unity/` stays under its own MIT licence. The firmware links binary libraries of Nordic Semiconductor and Espressif. Their terms are in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). The licence text is in `LICENSES/`.
<!-- k0:licence:end -->

## Origins

This firmware started as a rebase of two earlier firmwares: [Omi](https://github.com/BasedHardware/omi) and the [simplee-labs/memrii](https://github.com/simplee-labs/memrii) firmware, which was built on Omi. Both were a starting point and a source of ideas. They showed what a wearable recorder needs, such as reliable offline storage, button gestures and safe updates.

The firmware has since been rebuilt. It has its own shared core in plain C, its own Bluetooth service and relay protocol, its own storage design and its own board ports. It no longer follows either project, and it does not track their changes. Where it still uses a part of their work, that part is credited in `NOTICE` under its original licence.

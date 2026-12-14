# Credits

Texzel firmware stands on the work of many people. This file thanks them. It lists what the firmware uses and where each thing comes from. If we missed something, email licensing@texzel.com and we will add it.

The legal notices are in `NOTICE` and `THIRD_PARTY_NOTICES.md`. This file is the people and projects list. The licence of Texzel firmware is Apache-2.0 (see `LICENSE`).

## 1. The base Texzel was built on

Texzel was built and rebased on the work of Omi and of an earlier fork of Omi. They were the inspiration and the base. Texzel has since grown in its own direction. The earlier fork is named in the Origins line of the README, and its MIT notice is in `NOTICE`.

| Name | Licence | Link | What it is for |
|---|---|---|---|
| Omi (Based Hardware) | MIT | <https://github.com/BasedHardware/omi> | The wearable, its firmware and its app. Texzel was built and rebased on this work as inspiration and as a base. The MIT notices that the law requires are in NOTICE. |

Thank you to the Omi authors (Based Hardware Contributors) and to the people who worked on the earlier fork. Texzel is not made by, and not endorsed by, Based Hardware.

## 2. Platforms, SDKs and firmware parts

These are the platforms behind the firmware and its boards.

| Name | Licence | Link | What it is for |
|---|---|---|---|
| Zephyr RTOS | Apache-2.0 | <https://github.com/zephyrproject-rtos/zephyr> | The real time operating system under every firmware image. |
| nRF Connect SDK (sdk-nrf) | LicenseRef-Nordic-5-Clause, Apache-2.0, BSD-3-Clause | <https://github.com/nrfconnect/sdk-nrf> | Nordic's SDK for the nRF52840 and nRF5340 boards. |
| sdk-zephyr (Nordic's Zephyr) | Apache-2.0 | <https://github.com/nrfconnect/sdk-zephyr> | The Zephyr tree that the nRF Connect SDK uses. |
| nrfxlib: SoftDevice Controller and MPSL | LicenseRef-Nordic-5-Clause | <https://github.com/nrfconnect/sdk-nrfxlib> | Bluetooth controller and radio scheduler. Binary only. Use with Nordic chips only. |
| nRF Fuel Gauge library | LicenseRef-Nordic-5-Clause | <https://github.com/nrfconnect/sdk-nrfxlib> | Battery level model on the reSpeaker Clip. Binary only. |
| nrfx and hal_nordic | BSD-3-Clause | <https://github.com/NordicSemiconductor/nrfx> | Drivers for the Nordic peripherals. |
| ESP-IDF (Espressif) | Apache-2.0 | <https://github.com/espressif/esp-idf> | The Espressif IoT Development Framework. Its components reach Zephyr through hal_espressif. |
| hal_espressif | Apache-2.0 (the prebuilt Bluetooth and radio libraries have no source) | <https://github.com/zephyrproject-rtos/hal_espressif> | ESP-IDF parts and binary libraries for the ESP32-S3 boards. |
| MCUboot | Apache-2.0 | <https://github.com/mcu-tools/mcuboot> | The bootloader. Texzel adds patches to it (the patches stay Apache-2.0). |
| Seeed reSpeaker_Clip module | Apache-2.0 | <https://github.com/Seeed-Studio/reSpeaker_Clip> | Board files, drivers and five MCUboot patches for the reSpeaker Clip. The Clip board builds on it. |
| Seeed XIAO nRF52840 Sense and XIAO ESP32S3 Sense boards | Apache-2.0 (Zephyr board files); facts from the Seeed wiki | <https://wiki.seeedstudio.com/XIAO_BLE/> | Board support and pin facts. No wiki text is copied. |
| Opus codec (Xiph.Org and others) | BSD-3-Clause | <https://opus-codec.org/> | The audio codec in every image. Opus 1.6.1 comes with the Seeed module. |
| Mbed TLS and Oberon PSA crypto | Apache-2.0 | <https://github.com/Mbed-TLS/mbedtls> | Cryptography for pairing. |
| picolibc | BSD-3-Clause and others | <https://github.com/picolibc/picolibc> | The C library. |
| littlefs | BSD-3-Clause | <https://github.com/littlefs-project/littlefs> | A small file system. |
| FatFs | BSD-1-Clause style (FatFs licence) | <http://elm-chan.org/fsw/ff/> | FAT file system for the SD card. |
| speexdsp | BSD-3-Clause | <https://github.com/xiph/speexdsp> | Comes with the Seeed module. Not enabled. |
| Unity test framework | MIT | <https://github.com/ThrowTheSwitch/Unity> | Host tests only. |
| west | Apache-2.0 | <https://github.com/zephyrproject-rtos/west> | The workspace tool. |

The tools in `tools/` run on Python (PSF-2.0, https://www.python.org/).

## 3. Test audio

| Name | Licence | Link | What it is for |
|---|---|---|---|
| JFK speech sample, from the CrispASR samples | Public domain | <https://github.com/CrispStrobe/CrispASR> | `tests/fixtures/audio/`, test clips for the speech detector. |

## 4. Libraries that Texzel firmware depends on

Every dependency from the licence audit of 26/11/2026 is here with its licence and a link. The list is made from the lock files and the build files.

### Components

| Component | Version | Licence | How it is used |
|---|---|---|---|
| nRF Connect SDK (sdk-nrf) | v3.3.5 | LicenseRef-Nordic-5-Clause (most files), Apache-2.0, BSD-3-Clause | west module; compiled and linked into Nordic images |
| SoftDevice Controller, MPSL (nrfxlib) | with NCS v3.3.5 | LicenseRef-Nordic-5-Clause | prebuilt libraries, statically linked |
| nRF Fuel Gauge (nrfxlib/nrf_fuel_gauge) | with NCS v3.3.5 | LicenseRef-Nordic-5-Clause | prebuilt library, statically linked on the Clip (ports/zephyr/mf_fuel_gauge.c) |
| nrfx, hal_nordic | with NCS | BSD-3-Clause | compiled in |
| Zephyr RTOS (sdk-zephyr and upstream Zephyr for ESP32-S3) | with NCS v3.3.5 | Apache-2.0 | compiled in |
| MCUboot (bootloader/mcuboot) | with NCS | Apache-2.0 | separate bootloader image |
| Opus (from Seeed's reSpeaker_Clip module, lib/opus/opus) | 1.6.1 | BSD-3-Clause (plus royalty free patent grants from Xiph, Broadcom, Microsoft and others) | compiled into every Nordic image (CONFIG_OPUS_CODEC=y) and into ESP32-S3 images (MF_OPUS_XTENSA) |
| Seeed reSpeaker_Clip module (board files, drivers, patches tools) | v0.1.5 | Apache-2.0 | west module; the Clip board builds on it |
| speexdsp (inside the same module) | in module | BSD-3-Clause | not enabled by Texzel |
| hal_espressif | with upstream Zephyr | Apache-2.0 (source and the prebuilt blobs, zephyr/blobs/license.txt) | compiled and linked into ESP32-S3 images |
| mbedTLS, Oberon PSA crypto | with NCS | Apache-2.0 | compiled in if crypto is used (SMP pairing) |
| picolibc | with NCS | BSD-3-Clause and others | C library |
| littlefs, FatFs | with NCS | BSD-3-Clause, FatFs (BSD-1-Clause style) | only if file systems are enabled (raw disk access is used today) |
| liblc3 (NCS) and Nordic LC3 | in NCS | Apache-2.0 (Google liblc3), LicenseRef-Nordic-5-Clause (Nordic T2 LC3) | not used |
| Unity test framework (tests/unity/) | 2.6 era | MIT | host tests only, not in images |
| Rust crates of tools/bootsim (39 crates, data/firmware-bootsim-crates.tsv) | see TSV | MIT, Apache-2.0, BSD-2-Clause, Unlicense, Unicode-3.0 (all dual or permissive) | host simulator only, not shipped |
| web/bench/*.js | first party | owner | bench page |

### Code and facts taken from other projects

| Where in this repository | Taken from | Licence |
|---|---|---|
| boards/omi_cv1/board/boards/omi/Kconfig | Omi (Based Hardware) | MIT |
| boards/omi_cv1/board/boards/omi/nrf70_common*.dtsi | Nordic Semiconductor (nRF70 board files) | Apache-2.0 |
| boards/omi_cv1/sysbuild/pm_static_stock.yml layout, power off rules, card retry, battery guard rules | Omi | MIT |
| ports/zephyr/mf_audio_dmic.c (T5838 register write sequence, line parking), core/mf_micsleep.c (the sleep rules) | Omi t5838_aad.c, mic.c, mic_aad_fsm.c | MIT |
| patches/mcuboot/0006 | Omi mcuboot_boot_zephyr.c (Wind River, Arm, Nordic) | Apache-2.0 |
| patches/zephyr/0001, patches/zephyr_esp/0001 | Omi copy of Zephyr sdhc_spi.c (NXP) | Apache-2.0 |
| patches/zephyr/0002..0004, patches/zephyr_esp/0002..0003, patches/mcuboot/0007, 0008 | upstream Zephyr and MCUboot pull requests | Apache-2.0 |
| patches/mcuboot/0002-add-oled-display-support.patch | Seeed Technology ("Copyright (c) 2025 Seeed Technology Co., Ltd.") | Apache-2.0 |
| patches/mcuboot/0004-add-custom-mcumgr-commands.patch | "Copyright (c) 2024 Clip" (the reSpeaker Clip project) | Apache-2.0 |
| patches/mcuboot/0001, 0003, 0005 (with 0002 and 0004: "Seeed's five MCUboot patches", per patches/mcuboot/manifest) | Seeed reSpeaker_Clip patches/mcuboot/ | Apache-2.0 |
| patches/hal_espressif/0001 | own change to an Espressif header | Apache-2.0 (the file it changes) |
| ports/zephyr/mf_fuel_gauge.c | own code that calls the Nordic library | Apache-2.0 (header) |
| drivers/dmic/*esp32_i2s* | own code | Apache-2.0 (header) |
| Seeed XIAO wiki facts (pins) | Seeed wiki (GPL-3.0 text) | facts only, no text copied |
| the upstream fork firmware | ideas only (README "Origins") | MIT |

### Rust crates of the host boot simulator (`tools/bootsim`, not shipped in an image)

| Crate | Version | Licence | Link |
|---|---|---|---|
| block-buffer | 0.10.4 | MIT OR Apache-2.0 | <https://crates.io/crates/block-buffer> |
| cc | 1.11.3 | MIT OR Apache-2.0 | <https://crates.io/crates/cc> |
| cfg-if | 1.0.5 | MIT OR Apache-2.0 | <https://crates.io/crates/cfg-if> |
| cpufeatures | 0.2.17 | MIT OR Apache-2.0 | <https://crates.io/crates/cpufeatures> |
| crypto-common | 0.1.7 | MIT OR Apache-2.0 | <https://crates.io/crates/crypto-common> |
| digest | 0.10.7 | MIT OR Apache-2.0 | <https://crates.io/crates/digest> |
| find-msvc-tools | 0.1.15 | MIT OR Apache-2.0 | <https://crates.io/crates/find-msvc-tools> |
| generic-array | 0.14.7 | MIT | <https://crates.io/crates/generic-array> |
| getrandom | 0.2.17 | MIT OR Apache-2.0 | <https://crates.io/crates/getrandom> |
| itoa | 1.0.19 | MIT OR Apache-2.0 | <https://crates.io/crates/itoa> |
| libc | 0.2.191 | MIT OR Apache-2.0 | <https://crates.io/crates/libc> |
| log | 0.4.35 | MIT OR Apache-2.0 | <https://crates.io/crates/log> |
| mcuboot-sys | 0.1.0 | local (path) | part of MCUboot |
| memchr | 2.8.3 | Unlicense OR MIT | <https://crates.io/crates/memchr> |
| mfbootsim | 0.1.0 | local (path) | `tools/bootsim`, this repository |
| ppv-lite86 | 0.2.21 | MIT OR Apache-2.0 | <https://crates.io/crates/ppv-lite86> |
| proc-macro2 | 1.0.107 | MIT OR Apache-2.0 | <https://crates.io/crates/proc-macro2> |
| quote | 1.0.47 | MIT OR Apache-2.0 | <https://crates.io/crates/quote> |
| rand | 0.8.8 | MIT OR Apache-2.0 | <https://crates.io/crates/rand> |
| rand_chacha | 0.3.1 | MIT OR Apache-2.0 | <https://crates.io/crates/rand_chacha> |
| rand_core | 0.6.4 | MIT OR Apache-2.0 | <https://crates.io/crates/rand_core> |
| serde | 1.0.229 | MIT OR Apache-2.0 | <https://crates.io/crates/serde> |
| serde_core | 1.0.229 | MIT OR Apache-2.0 | <https://crates.io/crates/serde_core> |
| serde_derive | 1.0.229 | MIT OR Apache-2.0 | <https://crates.io/crates/serde_derive> |
| serde_json | 1.0.154 | MIT OR Apache-2.0 | <https://crates.io/crates/serde_json> |
| sha2 | 0.10.9 | MIT OR Apache-2.0 | <https://crates.io/crates/sha2> |
| shlex | 2.0.1 | MIT OR Apache-2.0 | <https://crates.io/crates/shlex> |
| simflash | 0.1.0 | local (path) | part of MCUboot |
| syn | 2.0.119 | MIT OR Apache-2.0 | <https://crates.io/crates/syn> |
| syn | 3.0.10 | MIT OR Apache-2.0 | <https://crates.io/crates/syn> |
| thiserror | 1.0.69 | MIT OR Apache-2.0 | <https://crates.io/crates/thiserror> |
| thiserror-impl | 1.0.69 | MIT OR Apache-2.0 | <https://crates.io/crates/thiserror-impl> |
| typenum | 1.20.1 | MIT OR Apache-2.0 | <https://crates.io/crates/typenum> |
| unicode-ident | 1.0.27 | (MIT OR Apache-2.0) AND Unicode-3.0 | <https://crates.io/crates/unicode-ident> |
| version_check | 0.9.5 | MIT/Apache-2.0 | <https://crates.io/crates/version_check> |
| wasi | 0.11.1+wasi-snapshot-preview1 | Apache-2.0 WITH LLVM-exception OR Apache-2.0 OR MIT | <https://crates.io/crates/wasi> |
| zerocopy | 0.8.65 | BSD-2-Clause OR Apache-2.0 OR MIT | <https://crates.io/crates/zerocopy> |
| zerocopy-derive | 0.8.65 | BSD-2-Clause OR Apache-2.0 OR MIT | <https://crates.io/crates/zerocopy-derive> |
| zmij | 1.0.23 | MIT | <https://crates.io/crates/zmij> |

## 5. People

* Sajid Ahamed, the owner and the author of Texzel.
* The contributors who signed the CLA (see `CONTRIBUTING.md`).
* Everyone named in `NOTICE`.

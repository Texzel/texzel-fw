# Building and testing

## On the computer (everything in core)

    cmake -S . -B build -G Ninja
    cmake --build build
    ctest --test-dir build --output-on-failure

The host build needs a C compiler and CMake 3.20 or newer. Unity (MIT) is in `tests/unity/`. Tests run under AddressSanitizer and UBSan
unless `-DMF_SANITIZE=OFF`.

## Shared fixtures

`tests/fixtures/` is a copy of `src/texzel_proto/fixtures/` of texzel-proto, the west project `modules/texzel-proto` of the workspace (`MF_WS`, default `~/ncs/mf-ws335`), pinned by tag in `west.yml`. After you move the pin (`west update texzel-proto`):

    python3 tools/sync_fixtures.py          # copy
    python3 tools/sync_fixtures.py --check  # fail if the copy is stale

## The Zephyr toolchain (Nordic boards and native_sim)

One workspace, one Python environment, one SDK. Nothing goes in `/tmp`; the sizes are for the home disk.

| What | Where | Size |
| --- | --- | --- |
| nRF Connect SDK v3.3.5 (`west.yml` pins it, shallow clones). The default `MF_WS` of every tool | `~/ncs/mf-ws335` (the first workspace, `~/ncs/mf-ws`, is v3.3.0 and stays selectable) | 3 GB |
| Python environment with west and the requirements of zephyr, nrf and mcuboot | `~/ncs/venv-3.3.0` | 1 GB |
| Zephyr SDK 0.17.4 (arm and Xtensa ESP32 S3 toolchains, host tools) | `~/zephyr-sdk/zephyr-sdk-0.17.4` | 2.5 GB |

Every tool uses the v3.3.5 workspace unless `MF_WS` says otherwise. To build against v3.3.0 run it with `MF_WS=~/ncs/mf-ws` (and `MF_OUT` for a separate output folder, so the two builds do not share one). `tools/mfverify` is green on the v3.3.5 workspace (the host suite, every Twister suite, the signed images and bootloader checks, every image build and the board checks), the Zephyr patches apply to v3.3.5 unchanged, and the CV1 bootloader still fits its partition. A new workspace is made as below, but
`west init -l` follows the symlink, so make the first manifest directory a real folder holding only `west.yml`, run `west update`, then replace it by the symlink.
The image version is 4.0.0, the first Texzel release, above the 3.2.0 the firmware inherits (`CONFIG_MF_FW_VERSION` in `ports/zephyr/Kconfig`; the shared fixtures keep their 0.1.0 sample records).

Setup, once (no root needed; `cmake`, `ninja`, `dtc`, `gperf` and a C compiler must already be installed):

```
uv venv ~/ncs/venv-3.3.0 && uv pip install --python ~/ncs/venv-3.3.0/bin/python west
mkdir -p ~/ncs/mf-ws335/.west && ln -s <this repository> ~/ncs/mf-ws335/texzel-fw
printf '[manifest]\npath = texzel-fw\nfile = west.yml\n' > ~/ncs/mf-ws335/.west/config
(cd ~/ncs/mf-ws335 && west update -n -o=--depth=1)
uv pip install --python ~/ncs/venv-3.3.0/bin/python -r ~/ncs/mf-ws335/zephyr/scripts/requirements.txt \
    -r ~/ncs/mf-ws335/nrf/scripts/requirements.txt -r ~/ncs/mf-ws335/bootloader/mcuboot/scripts/requirements.txt
# Zephyr SDK: download zephyr-sdk-0.17.4_linux-x86_64_minimal.tar.xz from github.com/zephyrproject-rtos/sdk-ng, unpack it into
# ~/zephyr-sdk, then
~/zephyr-sdk/zephyr-sdk-0.17.4/setup.sh -t arm-zephyr-eabi -t xtensa-espressif_esp32s3_zephyr-elf -h -c
```

(`west init -l` resolves the symlink and would put the workspace in the parent of this repository, which is why the `.west/config`
is written by hand.) `tools/mfw` runs west inside that workspace with the right environment; `tools/mfb` builds one image.

## Images

    tools/mfb sim      native_sim, the whole application on the host
    tools/mfb dk2      Omi DK2   xiao_ble/nrf52840/sense (Seeed's UF2 bootloader)
    tools/mfb dk1      Omi DK1   the same board, another capability record
    MF_CHARGE=100 tools/mfb dk2   the battery charges at 100 mA instead of 50 mA. Only for a cell of 400 mAh or more
    tools/mfb cv1      Omi CV1   omi/nrf5340/cpuapp (board files in boards/omi_cv1/board)
    MF_DEV=1 tools/mfb cv1   a bench build: no debug port lock, no watchdog. Not a release (docs/firmware-modes.md)
    tools/mfb clip     reSpeaker Clip   clip/nrf5340/cpuapp (Seeed's board files, west module modules/respeaker_clip)
    MF_DIAG=1 tools/mfb dk2   a tester's build with the diagnostics Bluetooth service; a release build has none. tools/check_release_config <image> reads a built image's options and fails on a tester's build.
    tools/mfb esp32s3  XIAO ESP32S3 Sense   second workspace, see below

Builds land in `~/.cache/mf-build/<image>` (`MF_OUT` overrides). Each board's own Kconfig fragment and devicetree overlay are in
`boards/<dir>/mf.conf` and `mf.overlay`; `tools/mfb` hands them to west because CMake does not know the board name before Zephyr is found.

Measured on 14/12/2026 with the toolchain above (the numbers move with every change):

| Image | Flash | RAM |
| --- | --- | --- |
| dk2 | 503 KB of 788 KB | 195 KB of 256 KB (76%) |
| dk1 | 502 KB of 788 KB | 191 KB of 256 KB (75%) |
| cv1 application | 478 KB of 920 KB | 213 KB of 436 KB (49%) |
| clip application | 498 KB of 920 KB | 216 KB of 436 KB (50%) |
| esp32s3 | 649 KB of 8192 KB | 306 KB of 320 KB (96%) |
| esp32s3_i2s | 650 KB of 8192 KB | 306 KB of 320 KB (96%) |
| esp32s3_pdm | 650 KB of 8192 KB | 306 KB of 320 KB (96%) |

The RAM holds the 12288 byte pre-roll, the 15360 byte Opus encoder state, the 24 KB application stack, the card buffers and the Bluetooth stack. The ESP32-S3 numbers are its data RAM, which is almost full.

## Tests on native_sim

```
tools/mfw twister -T texzel-fw/tests/zephyr -p native_sim/native/64 --outdir ~/.cache/mf-build/twister --clobber-output
```

`native_sim` runs the same `core/` and the same application as a board, with stand ins (`ports/zephyr/sim/`): the card is a file
(`--card=<path>`, `--card_sectors=<n>`, `--card_fresh`, `--card_rm`), the microphone plays a recording (`--audio=<path>`, the shared
`tests/fixtures/audio/jfk_16k.raw`), and Bluetooth is held in memory (BabbleSim is not used: it would test Zephyr's host stack, not
this firmware). `tests/zephyr/port` checks the six interfaces one by one; `tests/zephyr/app` runs the application: a blank card
waits for the owner, a relay formats it, speech is recorded and verified against its hash, a restart finds the ring, and tap, speak, tap
makes a memo and starts priority advertising. The app suite also covers this: the Opus packets in a recorded segment are decoded and are
speech, a relay reads a segment in chunks over the data characteristic, drops the link mid segment, resumes from the first byte it does
not hold, and the sha256 of what it holds matches the index entry, then `mark_sent` and `confirm` are acknowledged and only then does
the segment move on; and the recording rules survive a reboot (a damaged record is refused, a factory reset clears it). The
`tests/zephyr/opus` suite encodes the shared recording with the same setup as a board and decodes it on the host (500 frames, 4163 bytes
a second, correlation 0.996 with the input, encoder state 15268 of 15360 bytes). Run a suite on its own with `./zephyr.exe` in its build
directory.

The host suite (`cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build`) has `test_xfer` (the frames, the
read_segment messages and the GATT UUIDs against the fixtures shared with the Texzel server) and `test_settings` (the saved rules).

## ESP32 S3 (second workspace)

NCS does not carry `hal_espressif`, so this target uses upstream Zephyr in its own workspace:

    ~/ncs/venv-3.3.0/bin/west init -m https://github.com/zephyrproject-rtos/zephyr --mr v4.3.2 ~/ncs/mf-esp
    (cd ~/ncs/mf-esp && west update -n -o=--depth=1 hal_espressif mbedtls cmsis cmsis_6 picolibc && west blobs fetch hal_espressif)
    uv pip install --python ~/ncs/venv-3.3.0/bin/python "esptool>=5.0.2"
    tools/mfb esp32s3

It builds with the card, Bluetooth and the DMIC driver, see `boards/xiao_esp32s3/README.md`.

The last step of every ESP32-S3 build is `tools/stamp_image_length.py`: it writes the size of `zephyr.bin` into the length tag of the image, so that the board can report
`image_sha256` over the same bytes the server hashes (`docs/ota-ble.md`). `tools/stamp_image_length.py --check <zephyr.bin>` says whether a file is stamped. Stamp before
the file is hashed or published; a changed file needs the step again (the build does it).

The ESP32-S3 images also need the `hal_espressif` patch (run `tools/apply_esp_patches`, or `tools/mfw update` in that workspace). The configure step stops with a
message when it is missing. See the next section.

## Patches to modules

West cannot patch a module, so patches are real files in `patches/<module>/` with a `manifest` that names the checkout, the upstream revision
the patches were written against, and for each patch the file it changes and a marker line. `tools/apply_patches <module>` (the wrapper
`tools/apply_esp_patches`) does, for each patch and in this order: skip it when `git apply --reverse --check`
passes (already applied); apply it when `git apply --check` passes; report it as UNNEEDED when the marker line is no longer in the file (upstream
fixed it, so use upstream's own option and drop the patch); otherwise fail loudly with exit status 1. Running it twice changes nothing.
`tools/tests/test_apply_patches.py` covers the three cases.

`patches/zephyr/0005-mcumgr-serial-minimum-receive-size.patch` is zephyr commit `f7fc3e77`, the fix for CVE-2026-18747: the MCUmgr serial transport
read about 64 KB past its buffer after a frame that declared a packet length of 0 or 1. NCS 3.3.5 does not have it. `tools/tests/test_mcumgr_serial.py` (a step of
`tools/mfverify update`) fails when the workspace file lacks the check, and runs the function on the host with the 7 byte frame. Drop the patch when a later NCS carries the commit.
The ESP32-S3 images do not build this transport, so `patches/zephyr_esp` has no copy.

`patches/hal_espressif/0001-bt-sleep-from-kconfig.patch`: upstream hard codes the ESP32-S3 Bluetooth controller's sleep mode and sleep clock to 0,
so it never sleeps between connection events. The patch reads `CONFIG_ESP32_BT_CTLR_SLEEP_MODE_1` and the `CONFIG_ESP32_BT_CTLR_SLEEP_CLOCK_*` choice
(ports/zephyr/Kconfig). Each board's `mf.conf` picks the clock: the 32 kHz crystal when the board has one, else the main crystal, else the
internal RC (the DevKitC, DevKitM and XIAO boards have no 32 kHz crystal and use the main crystal). The port calls `esp_bt_sleep_enable()` after
`bt_enable()`. Compile checks in `ports/zephyr/mf_ble_gatt.c` fail the build unless the controller config really has mode 1 and the board's clock.
Not measured yet: the current saved by modem sleep (waiting on hardware and a power meter).

This repository holds the audio driver for this chip (`drivers/dmic/README.md`) and two generic boards that use it. `tools/mfb` puts this repository
into the workspace as a Zephyr module (`ZEPHYR_EXTRA_MODULES`), which is how the driver and its devicetree bindings are found:

    tools/mfb esp32s3_i2s   ESP32-S3-DevKitC-1, I2S microphone, SPI card   esp32s3_devkitc/esp32s3/procpu
    tools/mfb esp32s3_pdm   ESP32-S3-DevKitM-1, PDM microphone, SPI card   esp32s3_devkitm/esp32s3/procpu

The driver's register layer is checked on a computer against ESP-IDF's own driver (`tests/driver/README.md`):

    cmake -S tests/driver -B ~/.cache/mf-build/driver -G Ninja -DMF_IDF_SRC=~/.cache/esp-idf-ref
    cmake --build ~/.cache/mf-build/driver && ctest --test-dir ~/.cache/mf-build/driver

`-DMF_IDF_SRC` is optional (the recorded ESP-IDF sequences in `tests/fixtures/esp32_i2s` are enough to run the comparison). The ESP-IDF
reference is v5.1.6, whose I2S HAL matches the `hal_espressif` that west fetches for Zephyr 4.3.2 except for two additions the driver does not
use (`drivers/dmic/README.md`). The ESP-IDF checkout is read only and lives outside this repository:

    git clone --depth 1 --branch v5.1.6 --filter=blob:none --sparse https://github.com/espressif/esp-idf ~/.cache/esp-idf-ref
    git -C ~/.cache/esp-idf-ref sparse-checkout set components/driver components/hal components/soc components/esp_common components/esp_hw_support components/esp_system components/esp_rom components/freertos

The audio path on native_sim, fed from recorded PDM and I2S DMA buffers, is the Twister suite `tests/zephyr/dmic` (it runs with the others).

## XIAO ESP32S3 Sense

A supported target on the same footing as the two reference boards: `tools/mfb esp32s3` (benchmark image `tools/mfb bench-esp32s3`), board
`xiao_esp32s3/esp32s3/procpu/sense`, the microphone on the DMIC driver (PDM clock GPIO42, data GPIO41), the camera switched off in the overlay, the card
on the board's own SPI2 slot. Pins, tests and the bring up checklist are in `boards/xiao_esp32s3/README.md`. `tools/check_esp_boards.cmake` (ctest
`esp_boards`) keeps the three ESP32-S3 boards wired alike.

## ESP32-S3 power management and Opus

* `CONFIG_PM=y` on all three ESP32-S3 boards. Light sleep (Zephyr's PM state standby, the S3's `light_sleep`) is held off by a lock
  (`pm_policy_state_lock_get`) that the DMIC driver takes while a run goes and gives back at STOP or when START fails, and that the radio takes
  while it advertises or is connected (`CONFIG_MF_PM_LOCK_RADIO`, on by default: the controller's behaviour under light sleep is unmeasured). Native
  test: `tests/zephyr/dmic` (the lock is held exactly while the DMA runs, including a failed START). Whether light sleep saves current, and whether the
  radio survives it with the radio lock off, waits on hardware.
* Opus for Xtensa (`CONFIG_MF_OPUS_XTENSA`, default on for the S3): the module's own Opus sources, without the ARM files, compiled for the S3 as
  fixed point, the same code as the Nordic boards and as native_sim, so the packets are the same (`tests/zephyr/opus` decodes the native build of
  these sources). The ESP workspace has no reSpeaker_Clip module, so `tools/mfb` points the build at the NCS workspace's copy
  (`MF_OPUS_SRC`, default `~/ncs/mf-ws335/modules/respeaker_clip/lib/opus`; BSD 3 clause, which is the licence of Opus itself). Nothing else changed: the state
  (`CONFIG_MF_OPUS_STATE_BYTES` 15360), the settings and the thread stack (24 KB) are the Nordic boards'. The encode time per frame on the Xtensa LX7
  is not measured: the benchmark image reports `opus.encode_us` and `opus.cpu_pct` on the board.
* Wakeup counts: `tests/zephyr/wake` counts idle entries on native_sim (the event driven loop). On a board the benchmark's `wake.latency_us`
  and the idle phase of the battery rows are the first numbers to read, with `CONFIG_PM` on and off.

## Verifying a change

    tools/mfverify            host ctest, every Twister suite, every image (native_sim, DK2, DK1, CV1, Clip, the three ESP32-S3 boards)
    tools/mfverify host|twister|images

Run it before you commit a change.

`tools/sim_update_test` runs the firmware update path (mcumgr over UDP against a native_sim image with an SMP server) on the host; it is not part of `mfverify`. What it proves and what only a board can show is in `docs/mcumgr-sim.md`.

## Rules

* `core/` is plain C. It includes no platform header and names no board (`tools/check_core.cmake` enforces it on every build).
* Anything board specific is a capability value or lives under `boards/`.
* GitHub runs the host tests for every push and pull request (`.github/workflows/ci.yml`). It builds no board image, so run the Twister tests and `tools/mfb` for each image by hand.

## The brand source

One file holds the product name: `brand/brand.json` (name, short name, slug, domain, advertised Bluetooth name, a placeholder mark and the colour tokens). `python3 tools/gen_brand.py` makes three files from it. Do not edit them by hand, because a test fails when one is stale.

| Made file | Read by |
| --- | --- |
| `brand/Kconfig.brand` (the macros `MF_BRAND_NAME`, `MF_BRAND_SLUG` and `MF_BRAND_BLE_NAME`) | Every Kconfig root: `app/`, `bench/`, `ports/zephyr/` and `tests/zephyr/*/` |
| `web/bench/brand.js` | `web/bench/page.js` (the names of saved bundles and the Bluetooth name filter) |
| `web/bench/index.html`, made from `web/bench/index.html.in` | The browser: page title, heading and colour tokens |

`ports/zephyr/Kconfig` gives `BT_DEVICE_NAME` the default `$(MF_BRAND_BLE_NAME)`, and `tools/check_board_conf.cmake` fails if a board sets the name itself. C code reads `CONFIG_MF_BRAND_NAME`.

`tools/tests/test_brand.py` (ctest `brand`) has three checks. The sync check fails when a made file is stale. The lint check scans every string in the user facing files and fails on a bare product name, and each exception is in `tools/tests/brand_allowlist.txt` with a reason. The swap check builds the web page and every Kconfig root with the test brand in `tests/brand/brand_zorbix.json` and fails if any other name shows. The Kconfig swap check needs Zephyr's `kconfiglib.py` in the workspace and skips with a message when it is missing. `tools/tests/test_old_name_gate.py` is a strict gate: the previous product name is written nowhere in this repository, in a file or in a file name, except the proper name of the upstream fork in the licence notices.

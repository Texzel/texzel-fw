# What the update tests prove without a board

Signed images for the CV1 and the Clip, with MCUboot's own code deciding what to do with them on the layouts of the stock bootloaders, and a list of what only a board can answer. The stock bootloaders are overwrite only, with no revert (`docs/stock-bootloaders.md`). The own bootloader of the old Secure mode (swap, revert, counter) and its proofs are retired. They are at the archive tag of `docs/archive.md`.

## 1. What is proven

| Claim | How it is proven | Where |
| --- | --- | --- |
| The CV1 and Clip images fit the stock bootloaders: the same header, the same three TLVs (hash, key hash, RSA-2048 PSS signature, no counter), made by the build's own imgtool command. The build folder holds no bootloader | `tools/check_stock_layout.py` on the real build. The same raw file signed by `tools/bootsim/mfimg.py` is byte for byte the build's image | `tools/tests/test_update_images.py` (`StockImages`), `tools/tests/test_stock.py` |
| Overwrite only on the stock layouts: both images copied after a `test` or a `perm` mark, nothing reverts, an unmarked image is not installed, the CV1 refuses an older version and the Clip does not, seven kinds of bad image are refused with the running image untouched | MCUboot's `boot_go` built overwrite only (`mfbootsim-cv1stock`, `mfbootsim-clipstock`) on Omi's and Seeed's maps | `StockUpdate` |
| Power loss mid copy: a cut after (nearly) every flash operation, then a normal boot, ends on the new image. A write torn in half does too | the simulator's counter, about 1500 flash operations; torn writes at every operation | `StockPowerCut` |
| The one hole: on the CV1 a cut inside the first 4 to 20 bytes of the copy leaves no image. The Clip's bootloader has no such check and ends on the new image | the same simulator with the write cut after N bytes (`MF_BOOTSIM_TORN_BYTES`) | `StockPowerCut` |
| The Clip's application slot is accepted by Seeed's bootloader when the external flash has 64 KB sectors and refused when it has 4 KB ones | `clipstock` and `clipstock4k` layouts | `StockUpdate`, `docs/stock-bootloaders.md` section 6 |
| The update gate of the app: refusals of the check tool and the fit check | `tools/tests/test_ota.py` | `docs/ota-ble.md` |

## 2. The pieces

* `tools/bootsim/` builds `mfbootsim` from MCUboot's simulator (`bootloader/mcuboot/sim`), which compiles the real bootutil C code into a Rust harness with a flash simulator and a flash operation counter. `tools/bootsim/setup` makes a git ignored copy (`mcuboot-view/`) of the simulator with our changes applied by script, so nothing in the SDK is edited. `tools/bootsim/build` makes two binaries (`cv1stock`, `clipstock`). The first run fetches the pinned mbedtls revision from GitHub.
* `tools/bootsim/csupport/mf_shim.c` wraps MCUboot's own `boot_set_pending_multi`, `boot_set_confirmed_multi`, `boot_swap_type_multi` and `boot_read_swap_state_by_id`.
* `tools/bootsim/mfimg.py` holds the board table (signing numbers), signs with imgtool and drives `mfbootsim` from Python.
* `tools/sim_update_images` builds the native_sim recorder as 0.1.0 and 0.2.0 with the SMP server and wraps both with the sample key.

Run: `tools/mfverify update`.

Every layout number and its source is in `docs/stock-bootloaders.md` section 1.

## 3. Why MCUboot's simulator could not take our layouts as it is

1. The devices are a hard coded enum, not a table we can extend.
2. It compiles with 128 image sectors at most. Our slots have 240 (CV1) and 224 (Clip).
3. Its `ext/mbedtls` submodule folder is empty in the NCS checkout. A pinned revision is fetched instead.
4. NCS's fork of bootutil needs `__weak` and three config names, and the simulator's `-Werror` stops on NCS code.
5. It has no entry for imgtool made images, `boot_set_pending` or `boot_set_confirmed`.

Each of these is answered in `tools/bootsim/setup` and `build` (a script edit of the copy, a define, a shim), not by writing another bootloader. What the simulator cannot show: NCS network core specifics (the PCD handoff, the reset vector check). That the second image installs with the first is proven. That the network core accepts it is a board check.

## 4. Findings

1. **No bootloader refuses a downgrade on the Clip, and the CV1's only checks the version.** The app has its own floor (`docs/ota-ble.md`).
2. **The Clip application can update only when the external flash has 64 KB sectors.** Seeed's slots are 0xea000 and 0xf0000. See `docs/stock-bootloaders.md` section 6.
3. **The two images are not tied together.** A bad application image does not stop the radio image from installing (tested), so the board can run the old application on the new radio. The relay must check both images before it starts.
4. **The built images carry the firmware version.** `CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION` defaults to `CONFIG_MF_FW_VERSION`, and the radio image takes `SB_CONFIG_SECURE_BOOT_MCUBOOT_VERSION` (keep them equal). A test reads the CV1 and Clip images and checks each header.
5. **The DK2 and DK1 keep the UF2 bootloader** (no second slot, no MCUboot), so there is no swap to prove. `docs/mcumgr-sim.md` says what applies.
6. **The SD card and the CV1's second slot.** The card shares SPI3 with the NOR flash that holds the slot. Omi reports that its factory loader can read the slot wrongly when the card was left powered (`docs/stock-bootloaders.md` section 5). The firmware cannot change that loader.
7. **Mark the network core image first (NCSDK-34106).** When the application image is activated before the network core image, NCS's MCUboot skips the network core image. The rule is in the test rig (`Case.rig` marks the highest image first) and applies to any relay's update flow.

## 5. What cannot be proven here

* DK1 and DK2: no MCUboot, so nothing to simulate. The update there is the UF2 route.
* The ESP32-S3 images are not built for MCUboot.
* The stock bootloaders are not in this repository. The simulator runs MCUboot's own code with their configuration (overwrite only, RSA, their maps), which is the same code NCS 2.9.0 builds, not the shipped binary.
* Timing, wear, brown out of the real flash controller, and the radio.
* That the stock bootloader starts with the debug port lock on (`docs/firmware-modes.md`).
* The speed of the Bluetooth transfer, whether an upload resumes after the phone walks out of range, the network core hand off, and the erase unit of the Clip's external flash (if it is 4 KB, the application image is refused).

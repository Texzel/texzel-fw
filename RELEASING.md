# Releasing texzel-fw

## Version numbers

Texzel uses semantic versioning: `MAJOR.MINOR.PATCH`.

* PATCH: a fix that changes no behaviour that people rely on.
* MINOR: a new feature that does not break an old one.
* MAJOR: a change that breaks the protocol, the file format on the card or a setting.

The first release is `4.0.0`. This firmware comes from the Omi firmware, which ended at `3.2.0`. A recorder that runs `3.2.0` or older must see `4.0.0` as an upgrade. The CV1's stock bootloader checks versions, and 4.0.0 is above 3.2.0, so it accepts the update. `tools/tests/test_update_images.py` proves it on the stock layouts.

## The version floor (CV1 and Clip)

The stock bootloaders have no hardware counter. The application keeps a version floor in its settings (`docs/ota-ble.md`) and refuses an image below it. The signed `update_mode` command can raise the floor with `min_version`.

* A normal release keeps the floor. The app raises it to the running version 60 seconds after a start that ran.
* Raise `MF_UPDATE_MIN_VERSION` in `core/mf_update.h` only for a release that fixes a security fault. Say so in the release notes.
* There are no signing keys to keep. The images are signed with the public sample key of the stock bootloader (`docs/signing.md`).

## One source for each board build

The version is `CONFIG_MF_FW_VERSION` (default in `ports/zephyr/Kconfig`). It sets all of these:

* the `fw_version` in the capability record that the recorder sends
* the version in the MCUboot image header (`CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION` takes the same value)
* the version the server reads from the image, and compares with `fw_version` to confirm an update

The network core image of the CV1 and the Clip takes its version from `SB_CONFIG_SECURE_BOOT_MCUBOOT_VERSION` in each board's `sysbuild/sysbuild.conf`. Sysbuild cannot read Kconfig, so the value is typed there too. `test_one_version_for_a_board_build_and_it_is_4_0_0` fails when the three numbers are not equal.

## Build number: beta and stable releases of the same version

The MCUboot image header holds the version `X.Y.Z` and a build number (imgtool `--version X.Y.Z+B`). The build number tells a beta from a stable release with the same `X.Y.Z`, so the server (which keeps an image under board, version and build) never mixes them up:

| Release | Image header | Build number |
|---|---|---|
| `X.Y.Z` (stable) | `X.Y.Z+0` | 0 (also what an image built without `MF_RELEASE` has) |
| `X.Y.Z-beta.N` | `X.Y.Z+N` | N, 1 or more (`-beta.0` is refused, 0 is the stable build) |

Build a release with `MF_RELEASE`, for example `MF_RELEASE=4.1.0-beta.2 tools/mfb cv1`. `tools/mfb` then sets `CONFIG_MF_FW_VERSION` to `4.1.0` (the recorder says `4.1.0`, it never sees the build number), `CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION` to `4.1.0+2`, and for the CV1 and the Clip `SB_CONFIG_SECURE_BOOT_MCUBOOT_VERSION` to `4.1.0+2`. `tools/fw_version.py` makes the lines and the test `tools/tests/test_fw_version.py` keeps the rule. The release in the signed list must carry the same version (`texzel-fw-4.1.0-beta.2.bin` in `fw/<board>/beta/`); the server refuses an image whose header does not say the build number of its release. The recorder compares only `X.Y.Z`, so a beta and a stable release with the same `X.Y.Z` cannot replace each other on a recorder: bump `X.Y.Z` for the release that should be installed over a beta.

The firmware has no `VERSION` file. The benchmark build (`bench/`) has its own version (`MFB_FW_VERSION`) because it is a test tool and not a release.

## Tags

* Release tags are `v*` only. The firmware release tag is `v4.0.0`.
* Only release tags (`v*`) go to the public repository. Tags that mark work in progress stay private.
* Do not make a tag until the owner releases. The owner tags at release.

## To release

1. Change `CONFIG_MF_FW_VERSION` in `ports/zephyr/Kconfig` and the two `sysbuild.conf` files. Update the number in `test_one_version_for_a_board_build_and_it_is_4_0_0`.
2. Run `tools/mfverify host`, then `tools/mfverify update`, then `tools/mfverify images` (the last one builds every board and runs `tools/check_release_config`).
3. Commit the change.
4. The owner makes the tag (`git tag v4.0.0`) and pushes it to the public repository.
5. Upload the signed images to the server. The server reads the version from each image header.

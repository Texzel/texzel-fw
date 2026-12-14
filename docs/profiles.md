# Device profiles in the firmware

This page says what the firmware does. The profile files and their schema belong to texzel-proto (`devices/<vendor>/<model>.json`). The firmware only embeds an id and a hash, reports them, and checks its own build against the file.

## What the build embeds

* `boards/profiles.txt` maps each image to a profile id (for example `dk2` to `omi/dk2`). The ids are the firmware's guess until the server's registry fixes them. Change a line there when it does.
* `tools/mfb` writes `CONFIG_MF_PROFILE` (the id) and `CONFIG_MF_PROFILE_HASH` (the SHA-256 of `<profile dir>/<id>.json`, 64 hex digits) into the build. The profile dir is `MF_PROFILE_DIR`, default `devices/` of the `texzel-proto` west project (`modules/texzel-proto` in the workspace, pinned by tag in `west.yml`). A build with no profile file has the id and no hash. The server then treats the type as unknown (minimum offer).

## What the capability record says

Three additive fields. The protocol stays version 1. A build with no profile id sends none of them, so an old record is the same byte for byte.

* `profile`: the id.
* `profile_hash`: the hash above. Left out when the build had no file.
* `clusters`: live values only, which the profile file cannot know. Today: `runtime` with `rev` (the runtime API revision of this image, 0 because no runtime is built yet) and `free_app` (free app space, 0 for the same reason), and `camera` with `on` (only on a board that has a camera; none has one built yet).

## `tools/check_profile`

`tools/check_profile dk2 dk1 cv1 clip esp32s3 esp32s3_i2s esp32s3_pdm` reads the builds in `MF_OUT` and fails when:

* the build embeds another id than `boards/profiles.txt`, or a hash that is not the hash of the file (build again with `tools/mfb`);
* the overlay of the build (`zephyr.dts`) declares a display, a camera or touch and the profile has no such cluster, or the profile has the cluster and the overlay has no such hardware.

Buttons and leds only give a warning. A missing profile file is not a failure unless you pass `--require`. `tools/mfverify` runs it after the builds. The check assumes `"clusters"` in the profile file is a list of objects with a `name`, or an object keyed by name. Correct it in the tool if the server's schema differs.

## Not checked yet

The real profile files were not committed when this was written. The check has run on made up files only (`tools/tests/test_profile.py`) and on a DK2 build with a made up file.

# Signing the CV1 and Clip images

There is no own signing key. The build signs the images, and the board checks them with the key that its stock bootloader already holds.

## What is signed

| Image | Checked by | Key |
|---|---|---|
| Application core image | The stock MCUboot of the board (overwrite only) | RSA-2048, the public sample key of MCUboot (`root-rsa-2048.pem`). The CV1 and the Clip trust the same file. |
| Network core radio image | The stock MCUboot, which hands it to the network core | The key of the build (the SDK default on the CV1, Seeed's key on the Clip). See `docs/stock-bootloaders.md` section 5. |

The sample key is public, so a signature from it proves nothing about who made the image. It only makes the image fit the stock bootloader. The real checks are in the application and on the server (`docs/ota-ble.md`): the signed `update_mode` command with the image hash, the version floor and the copy guard.

## How a build signs

`tools/mfb cv1` and `tools/mfb clip` sign with the sample key and make `app/zephyr/zephyr.signed.bin`. The sysbuild uses the stock partition map and overwrite only. No bootloader is built. `tools/check_stock_layout.py` checks the result (`docs/stock-bootloaders.md`).

The DK1 and DK2 are not signed. Seeed's UF2 bootloader takes any UF2 file.

## What this means

* No key to back up. No key to rotate. No key to lose.
* The signature is not an access control. Do not rely on it.
* Where the server must be sure that a recorder gets the image it approved, it puts the SHA-256 of the signed image in the signed `update_mode` command, and the recorder checks the slot hash before it starts the copy (`docs/ota-ble.md`).

The old own keys and their signing flow are kept at the tag named in `docs/archive.md`.

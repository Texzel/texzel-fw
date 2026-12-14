"""The ESP32-S3 image reports image_sha256 over the same bytes the server hashes (docs/ota-ble.md, "The hash of the running image").

  * tools/stamp_image_length.py writes the size of the file into the length tag and changes nothing else; it refuses a file with no tag or two.
  * tests/flat_hash.c is the host build of the firmware's routine (read the tag, check it, hash the flash from offset 0 for `length` bytes with core/mf_update.c). Its answer
    is compared with hashlib.sha256 of the whole file, which is what the server stores for an upload (texzel_server/firmware.py: hashlib.sha256(data)).
The sample image has the layout of a real zephyr.bin: an ESP image header with 4 segments, 0xFF padding to 0x20000, and the application bytes after it. No key is used.
The helper binary comes from the MF_FLAT_HASH environment variable (ctest sets it); without it the tests that need it are skipped."""

import hashlib
import importlib.util
import os
import random
import re
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent
TOOL = ROOT / "tools" / "stamp_image_length.py"
FLAT_HASH = os.environ.get("MF_FLAT_HASH") or ""
TMP = os.environ.get("TMPDIR") or None
APP_AT = 0x20000

spec = importlib.util.spec_from_file_location("stamp_image_length", TOOL)
stamp_mod = importlib.util.module_from_spec(spec)
spec.loader.exec_module(stamp_mod)


def sample_image(app_len: int = 5003, tag_at: int = 0x1200, magic: bytes = stamp_mod.MAGIC, copies: int = 1, seed: int = 7) -> bytes:
    """An unstamped flat image: ESP header and segments, padding, then `app_len` application bytes with the tag `copies` times."""
    rnd = random.Random(seed)
    head = struct.pack("<BBBBI", 0xE9, 4, 2, 0x3F, 0x40385004) + bytes.fromhex("ee0000000900000000ffff0000000000")
    for load, size in ((0x3FC9B8E0, 0x496C), (0x40374000, 0x1000), (0x50000000, 8), (0x600FE000, 0x44)):
        head += struct.pack("<II", load, size) + bytes(rnd.randrange(256) for _ in range(min(size, 0x200))).ljust(size, b"\x01")
    img = bytearray(head.ljust(APP_AT, b"\xff"))
    app = bytearray(rnd.randrange(256) for _ in range(app_len))
    app = bytearray(b if b != magic[0] else b ^ 1 for b in app)      # no accidental magic in the pattern
    for i in range(copies):
        at = tag_at + i * 64
        app[at:at + 16] = magic + b"\xff" * 8
    return bytes(img + app)


class StampTool(unittest.TestCase):
    def test_stamp_writes_the_file_size_and_nothing_else(self):
        raw = sample_image()
        out = stamp_mod.stamp(raw)
        self.assertEqual(len(out), len(raw))
        diff = [i for i in range(len(raw)) if raw[i] != out[i]]
        at = raw.find(stamp_mod.MAGIC)
        self.assertTrue(all(at + 8 <= i < at + 16 for i in diff), diff)
        self.assertEqual(struct.unpack_from("<II", out, at + 8), (len(raw), (~len(raw)) & 0xFFFFFFFF))
        self.assertEqual(stamp_mod.stamped_length(out), len(raw))
        self.assertIsNone(stamp_mod.stamped_length(raw))
        self.assertEqual(stamp_mod.stamp(out), out)         # again: the same bytes

    def test_refusals(self):
        with self.assertRaises(stamp_mod.StampError):
            stamp_mod.stamp(bytes(0x20000))                                   # no tag
        with self.assertRaises(stamp_mod.StampError):
            stamp_mod.stamp(sample_image(copies=2))                           # two tags
        ram = bytearray(sample_image())
        at = ram.find(stamp_mod.MAGIC)
        ram[at:at + 8] = b"\xff" * 8
        ram[1396:1404] = stamp_mod.MAGIC                                      # the tag in a RAM segment of the ESP image (esptool's checksum covers it)
        with self.assertRaises(stamp_mod.StampError):
            stamp_mod.stamp(bytes(ram))
        with self.assertRaises(stamp_mod.StampError):
            stamp_mod.stamp(b"MFIMGLEN" + bytes(8))                           # smaller than an image
        with self.assertRaises(stamp_mod.StampError):
            stamp_mod.stamp(sample_image(app_len=4000, tag_at=3990)[:APP_AT + 3990 + 12])   # the tag runs past the end

    def test_cli_stamps_in_place_and_checks(self):
        with tempfile.TemporaryDirectory(dir=TMP) as d:
            path = Path(d) / "zephyr.bin"
            path.write_bytes(sample_image())
            self.assertEqual(subprocess.run([str(TOOL), "--check", str(path)]).returncode, 1)
            self.assertEqual(subprocess.run([str(TOOL), str(path)], capture_output=True).returncode, 0)
            self.assertEqual(subprocess.run([str(TOOL), "--check", str(path)]).returncode, 0)
            self.assertEqual(subprocess.run([str(TOOL), str(Path(d) / "missing.bin")], capture_output=True).returncode, 2)
            path.write_bytes(path.read_bytes() + b"\x00")                       # the file grew after the stamp: the check sees it
            self.assertEqual(subprocess.run([str(TOOL), "--check", str(path)]).returncode, 1)

    def test_magic_is_the_one_in_the_c_header(self):
        text = (ROOT / "core" / "mf_update.h").read_text()
        m = re.search(r"MF_IMAGE_TAG_MAGIC_INIT\s*\{([^}]*)\}", text)
        self.assertIsNotNone(m)
        chars = bytes(ord(c.strip().strip("'")) for c in m.group(1).split(","))
        self.assertEqual(chars, stamp_mod.MAGIC)
        self.assertIn("MF_IMAGE_TAG_LEN 16u", text)
        self.assertEqual(stamp_mod.TAG_LEN, 16)


@unittest.skipUnless(FLAT_HASH and os.access(FLAT_HASH, os.X_OK), "MF_FLAT_HASH (the host build of the firmware's hash routine) is not set")
class FirmwareHashEqualsServerHash(unittest.TestCase):
    def run_helper(self, data: bytes, *extra: str) -> tuple[int, str]:
        with tempfile.TemporaryDirectory(dir=TMP) as d:
            path = Path(d) / "zephyr.bin"
            path.write_bytes(data)
            r = subprocess.run([FLAT_HASH, str(path), *extra], capture_output=True, text=True)
            return r.returncode, r.stdout.strip()

    def test_reported_hash_equals_the_hash_of_the_file(self):
        for app_len in (5003, 4096, 70001, 532636):
            raw = stamp_mod.stamp(sample_image(app_len=app_len, tag_at=0x1200))
            rc, got = self.run_helper(raw)
            self.assertEqual(rc, 0)
            self.assertEqual(got, hashlib.sha256(raw).hexdigest(), app_len)       # what the server stores for this upload

    def test_flash_bytes_after_the_image_are_not_hashed(self):
        raw = stamp_mod.stamp(sample_image())
        rc, got = self.run_helper(raw + b"\x5a" * 3000)                          # the flash holds more after the image (the storage area)
        self.assertEqual((rc, got), (0, hashlib.sha256(raw).hexdigest()))

    def test_a_different_image_with_the_same_version_has_another_hash(self):
        a = stamp_mod.stamp(sample_image(seed=1))
        b = stamp_mod.stamp(sample_image(seed=2))
        self.assertNotEqual(self.run_helper(a)[1], self.run_helper(b)[1])

    def test_unstamped_or_broken_tag_reports_nothing(self):
        raw = sample_image()
        self.assertEqual(self.run_helper(raw), (1, ""))                          # not stamped: no field
        stamped = bytearray(stamp_mod.stamp(raw))
        at = stamped.find(stamp_mod.MAGIC)
        stamped[at + 12] ^= 0x01                                                 # the inverse no longer matches
        self.assertEqual(self.run_helper(bytes(stamped)), (1, ""))
        good = stamp_mod.stamp(raw)
        self.assertEqual(self.run_helper(good, str(len(good) - 1)), (1, ""))     # a length longer than the flash

    def test_real_build_if_present(self):
        out = Path(os.environ.get("MF_OUT") or Path.home() / ".cache" / "mf-build")
        found = [p for p in (out / n / "zephyr" / "zephyr.bin" for n in ("esp32s3", "esp32s3_i2s", "esp32s3_pdm")) if p.is_file()]
        checked = 0
        for p in found:
            data = p.read_bytes()
            try:
                if stamp_mod.stamped_length(data) is None:
                    continue
            except stamp_mod.StampError:
                continue                                                          # an older build, made before the tag existed
            rc, got = self.run_helper(data, str(8 << 20))
            self.assertEqual((rc, got), (0, hashlib.sha256(data).hexdigest()), str(p))
            checked += 1
        if not checked:
            self.skipTest("no stamped ESP32-S3 build in " + str(out))


@unittest.skipUnless((ROOT.parent / "texzel" / "texzel_server" / "firmware.py").is_file(), "the server repository is not next to this one")
class ServerPremise(unittest.TestCase):
    def test_the_server_hashes_the_whole_uploaded_file(self):
        text = (ROOT.parent / "texzel" / "texzel_server" / "firmware.py").read_text()
        self.assertIn("sha = hashlib.sha256(data).hexdigest()", text)


if __name__ == "__main__":
    unittest.main()

"""The signed Bluetooth update of the CV1 and the Clip on the stock bootloader, as far as a computer can show it (docs/ota-ble.md).

  * tools/check_ota_fit.py: the size and partition checks, on partition maps and images made here (overwrite only: one trailer sector).
  * tools/update_ble: checks a signed image and refuses (below the minimum version, bad magic, a wrong board, too large, no peer). It sends nothing without --run.
    mcumgr is a fake that leaves a marker file when it is called.
The images are fake: an MCUboot header, a hash TLV and padding. No key of any kind is made or used."""

import hashlib
import importlib.machinery
import importlib.util
import os
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent
TOOLS = ROOT / "tools"
TMP = os.environ.get("TMPDIR") or None

PARTITIONS = """mcuboot_primary:
  address: 0x10000
  end_address: 0x100000
  region: flash_primary
  size: {size}
mcuboot_secondary:
  address: 0x0
  end_address: {size}
  region: external_flash
  size: {size}
"""


def run(cmd, **env):
    e = dict(os.environ)
    e.update(env)
    return subprocess.run(cmd, capture_output=True, text=True, env=e)


def fake_image(version=(4, 0, 1), body=4096, pad=300, magic=0x96F3B83D, hash_bytes=None) -> bytes:
    """A signed looking image: header (0x200), body, the TLV info with one SHA-256 TLV and one signature TLV, and padding bytes after it."""
    hdr = struct.pack("<IIHHIIBBHI", magic, 0, 0x200, 0, body, 0, version[0], version[1], version[2], 0)
    hdr = hdr + b"\0" * (0x200 - len(hdr))
    payload = bytes(range(256)) * (body // 256) + b"\1" * (body % 256)
    h = hash_bytes or hashlib.sha256(hdr + payload).digest()
    tlvs = struct.pack("<BBH", 0x10, 0, 32) + h + struct.pack("<BBH", 0x20, 0, 8) + b"\2" * 8
    info = struct.pack("<HH", 0x6907, 4 + len(tlvs)) + tlvs
    return hdr + payload + info + b"\xff" * pad


class Fit(unittest.TestCase):
    def setUp(self):
        self.d = Path(tempfile.mkdtemp(dir=TMP))

    def check(self, image_bytes: int, size="0xf0000"):
        (self.d / "p.yml").write_text(PARTITIONS.format(size=size))
        (self.d / "i.bin").write_bytes(b"\0" * image_bytes)
        return run([sys.executable, str(TOOLS / "check_ota_fit.py"), "--partitions", str(self.d / "p.yml"), "--image", str(self.d / "i.bin")])

    def test_an_image_with_room_to_spare_passes_and_the_line_says_how_much(self):
        r = self.check(500_000)
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertIn("headroom", r.stdout)

    def test_the_trailer_is_one_sector_not_two(self):
        r = self.check(0xF0000 - 0x1000 - 0x2000)  # exactly the headroom left
        self.assertEqual(r.returncode, 0, r.stdout)

    def test_an_image_larger_than_the_slot_less_the_trailer_fails(self):
        r = self.check(0xF0000 - 0x1000 + 1)
        self.assertEqual(r.returncode, 1)
        self.assertIn("too large", r.stdout)

    def test_an_image_that_fits_with_no_room_for_the_next_release_fails(self):
        r = self.check(0xF0000 - 0x1000 - 100)
        self.assertEqual(r.returncode, 1)
        self.assertIn("headroom", r.stdout)

    def test_a_missing_partition_map_fails(self):
        r = run([sys.executable, str(TOOLS / "check_ota_fit.py"), "--partitions", str(self.d / "none.yml"), "--image", str(self.d / "i.bin")])
        self.assertEqual(r.returncode, 1)

    def test_a_board_without_the_door_is_refused(self):
        r = run([sys.executable, str(TOOLS / "check_ota_fit.py"), "dk2"])
        self.assertEqual(r.returncode, 1)
        self.assertIn("only cv1 and clip", r.stdout)


class Ble(unittest.TestCase):
    def setUp(self):
        self.d = Path(tempfile.mkdtemp(dir=TMP))
        self.marker = self.d / "mcumgr-was-called"
        fake = self.d / "mcumgr"
        fake.write_text(f"#!/bin/sh\ntouch {self.marker}\nexit 1\n")
        fake.chmod(0o755)
        loader = importlib.machinery.SourceFileLoader("update_ble", str(TOOLS / "update_ble"))
        spec = importlib.util.spec_from_loader("update_ble", loader)
        self.mod = importlib.util.module_from_spec(spec)
        loader.exec_module(self.mod)

    def write(self, data: bytes, folder="cv1") -> Path:
        p = self.d / folder / "app" / "zephyr" / "zephyr.signed.bin"
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)
        return p

    def ble(self, *args):
        return run([sys.executable, str(TOOLS / "update_ble"), *args], MF_MCUMGR=str(self.d / "mcumgr"))

    def test_a_good_image_prints_the_hash_of_the_signed_part_and_the_commands_and_sends_nothing(self):
        data = fake_image()
        p = self.write(data)
        r = self.ble("cv1", str(p))
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        total = len(data) - 300
        self.assertIn(hashlib.sha256(data[:total]).hexdigest(), r.stdout)
        self.assertNotIn(hashlib.sha256(data).hexdigest(), r.stdout, "the padding is not part of the hash")
        self.assertIn(f"signed part {total} bytes", r.stdout)
        self.assertIn("--conntype ble", r.stdout)
        self.assertIn("image upload", r.stdout)
        self.assertIn("image test", r.stdout)
        self.assertIn("Nothing was sent", r.stdout)
        self.assertFalse(self.marker.exists())

    def test_the_hash_is_of_the_bytes_up_to_the_end_of_the_tlv_area_whatever_follows(self):
        a = self.mod.inspect(fake_image(pad=10))
        b = self.mod.inspect(fake_image(pad=5000))
        self.assertEqual(a["sha256"], b["sha256"])
        self.assertEqual(a["total"], b["total"])

    def test_an_image_below_the_minimum_version_is_refused(self):
        p = self.write(fake_image(version=(3, 9, 9)))
        r = self.ble("cv1", str(p))
        self.assertEqual(r.returncode, 1)
        self.assertIn("MF_UPDATE_MIN_VERSION", r.stderr)
        self.assertFalse(self.marker.exists())

    def test_an_image_below_the_floor_or_the_running_version_is_refused(self):
        p = self.write(fake_image(version=(4, 0, 1)))
        r = self.ble("cv1", str(p), "--floor", "4.1.0")
        self.assertEqual(r.returncode, 1)
        self.assertIn("floor", r.stderr)
        r = self.ble("cv1", str(p), "--running", "4.2.0")
        self.assertEqual(r.returncode, 1)
        self.assertIn("older image", r.stderr)

    def test_a_bad_magic_is_refused(self):
        p = self.write(fake_image(magic=0x12345678))
        r = self.ble("cv1", str(p))
        self.assertEqual(r.returncode, 1)
        self.assertIn("magic", r.stderr)

    def test_a_file_cut_short_is_refused(self):
        p = self.write(fake_image()[:-320])
        r = self.ble("cv1", str(p))
        self.assertEqual(r.returncode, 1)
        self.assertIn("cut short", r.stderr)

    def test_the_wrong_board_is_refused(self):
        p = self.write(fake_image(), folder="dk2")
        r = self.ble("dk2", str(p))
        self.assertEqual(r.returncode, 1)
        self.assertIn("no update door", r.stderr)
        p = self.write(fake_image(), folder="clip")
        r = self.ble("cv1", str(p))
        self.assertEqual(r.returncode, 1)
        self.assertIn("build folder of clip", r.stderr)

    def test_an_image_too_large_for_the_slot_is_refused(self):
        p = self.write(fake_image(body=0xEA000), folder="clip")
        r = self.ble("clip", str(p))
        self.assertEqual(r.returncode, 1)
        self.assertIn("too large", r.stderr)

    def test_run_needs_the_name_of_the_recorder_and_sends_nothing_without_it(self):
        p = self.write(fake_image())
        r = self.ble("cv1", str(p), "--run", "--yes")
        self.assertEqual(r.returncode, 1)
        self.assertIn("--peer", r.stderr)
        self.assertFalse(self.marker.exists())

    def test_the_tool_holds_no_key_code(self):
        text = (TOOLS / "update_ble").read_text()
        for word in ("PRIVATE KEY", "imgtool", "--sign"):
            self.assertNotIn(word, text.split('"""')[2], word)


if __name__ == "__main__":
    unittest.main()

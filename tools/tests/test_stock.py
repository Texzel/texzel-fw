"""tools/check_stock_layout.py and tools/check_release_config on a CV1 and a Clip (docs/stock-bootloaders.md).

Run:  ~/ncs/venv-3.3.0/bin/python -m unittest discover -s tools/tests -p test_stock.py

The passing case is a copy of the few files of the real builds (tools/mfb cv1, tools/mfb clip in $MF_OUT). Each failing case changes one thing in the copy:
a moved partition, a swap mode image, a bootloader left in the folder, the wrong key, a counter, a missing debug port lock, a bootloader of ours.
The cases skip when the build folders are missing. Working files go under ~/.cache/mf-test."""

import os
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent
OUT = Path(os.environ.get("MF_OUT", Path.home() / ".cache" / "mf-build"))
BASE = Path.home() / ".cache" / "mf-test"
PY = os.environ.get("MF_PY", str(Path.home() / "ncs/venv-3.3.0/bin/python"))
FILES = ["app/zephyr/.config", "partitions.yml", "app/zephyr/zephyr.signed.bin", "signed_by_mcuboot_and_b0_ipc_radio.bin", "ipc_radio/zephyr/.config", "app/zephyr/zephyr.elf"]


class Stock(unittest.TestCase):
    def setUp(self):
        BASE.mkdir(parents=True, exist_ok=True)
        self.tmp = Path(tempfile.mkdtemp(dir=BASE))
        self.addCleanup(shutil.rmtree, self.tmp, True)

    def copy(self, board, name=None):
        src = OUT / board
        if not all((src / f).exists() for f in FILES):
            self.skipTest(f"{src}: no build (tools/mfb {board})")
        dst = self.tmp / (name or board)
        for f in FILES:
            (dst / f).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy(src / f, dst / f)
        return dst

    def stock(self, board, base):
        return subprocess.run([PY, str(ROOT / "tools" / "check_stock_layout.py"), board, str(base)], capture_output=True, text=True)

    def release(self, name):
        return subprocess.run([str(ROOT / "tools" / "check_release_config"), name], capture_output=True, text=True, env={**os.environ, "MF_OUT": str(self.tmp), "MF_PY": PY})

    def edit(self, path, old, new, count=1):
        text = path.read_text()
        self.assertIn(old, text)
        path.write_text(text.replace(old, new, count))

    def test_the_clip_stock_map_has_seeeds_partitions_unchanged_and_only_ram_added(self):
        seeed = Path.home() / "ncs/mf-ws335/modules/respeaker_clip/boards/seeed/clip/pm_static_clip_nrf5340_cpuapp.yml"
        if not seeed.exists():
            self.skipTest("no respeaker_clip module in the workspace")
        import yaml

        mine = yaml.safe_load((ROOT / "boards/respeaker_clip/sysbuild/pm_static_stock.yml").read_text())
        theirs = yaml.safe_load(seeed.read_text())
        for name, part in theirs.items():
            self.assertEqual(mine.get(name), part, name)  # the flash partitions that the installed bootloader reads are Seeed's, entry for entry
        for name in set(mine) - set(theirs):
            self.assertEqual(mine[name]["region"], "sram_primary", name)  # what is added is RAM only (the crash note area, docs/safe-mode.md)

    def test_a_crash_note_area_that_moved_or_reaches_into_the_loaders_ram_fails(self):
        for board, now, why in (("cv1", "0x2006e000", "sram_retained_mem"), ("clip", "0x2004a000", "sram_retained_mem")):
            with self.subTest(board=board):
                base = self.copy(board)
                text = (base / "partitions.yml").read_text()
                block = re.search(r"^sram_retained_mem:\n(?:  .*\n)+", text, re.M).group(0)
                (base / "partitions.yml").write_text(text.replace(block, re.sub(r"address: 0x[0-9a-f]+", f"address: {now}", block, count=1)))
                r = self.stock(board, base)
                self.assertEqual(r.returncode, 1, r.stdout)
                self.assertIn(why, r.stdout)

    def test_the_cv1_stock_map_has_the_partitions_that_omis_bootloader_reads(self):
        omi = Path(os.environ.get("MF_OMI_PM_STATIC") or ROOT.parent / "texzel-app" / "omi" / "firmware" / "boards" / "omi" / "pm_static.yml")
        if not omi.exists():
            self.skipTest("no Omi checkout (set MF_OMI_PM_STATIC to the pm_static.yml of Omi's firmware, or put texzel-app next to this repository)")
        import yaml

        mine = yaml.safe_load((ROOT / "boards/omi_cv1/sysbuild/pm_static_stock.yml").read_text())
        theirs = yaml.safe_load(omi.read_text())
        for name, part in theirs.items():
            if not (name.startswith("mcuboot") or name in ("pcd_sram", "external_flash")):
                continue  # what the bootloader reads. The rest (the application area, RAM) differs by design or by the age of the copy; docs/stock-bootloaders.md
            self.assertIn(name, mine)
            self.assertEqual((mine[name]["address"], mine[name]["size"]), (part["address"], part["size"]), name)

    def test_a_real_build_passes_both_checks(self):
        for board in ("cv1", "clip"):
            with self.subTest(board=board):
                base = self.copy(board)
                r = self.stock(board, base)
                self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
                r = self.release(board)
                self.assertEqual(r.returncode, 0, r.stdout)

    def test_a_moved_partition_fails(self):
        for board, part, was, now in (("cv1", "mcuboot_primary", "size: 0xf0000", "size: 0xe0000"), ("clip", "mcuboot_secondary", "size: 0xf0000", "size: 0xe0000")):
            with self.subTest(board=board):
                base = self.copy(board)
                text = (base / "partitions.yml").read_text()
                block = re.search(rf"^{part}:\n(?:  .*\n)+", text, re.M).group(0)
                (base / "partitions.yml").write_text(text.replace(block, block.replace(was, now)))
                r = self.stock(board, base)
                self.assertEqual(r.returncode, 1)
                self.assertIn(f"partition {part}", r.stdout)

    def test_a_wider_clip_bootloader_than_seeeds_fails(self):
        base = self.copy("clip")
        text = (base / "partitions.yml").read_text()
        block = re.search(r"^mcuboot:\n(?:  .*\n)+", text, re.M).group(0)
        (base / "partitions.yml").write_text(text.replace(block, block.replace("0x16000", "0x18000")))
        r = self.stock("clip", base)
        self.assertEqual(r.returncode, 1)
        self.assertIn("partition mcuboot", r.stdout)

    def test_an_image_made_for_swap_fails(self):
        base = self.copy("cv1")
        self.edit(base / FILES[0], "CONFIG_MCUBOOT_IMGTOOL_OVERWRITE_ONLY=y", "# CONFIG_MCUBOOT_IMGTOOL_OVERWRITE_ONLY is not set")
        r = self.stock("cv1", base)
        self.assertEqual(r.returncode, 1)
        self.assertIn("overwrite only", r.stdout)

    def test_a_bootloader_left_in_the_build_fails(self):
        for left in ("merged.hex", "mcuboot/zephyr/zephyr.elf", "b0n/zephyr/zephyr.elf"):
            with self.subTest(left=left):
                base = self.copy("cv1", "cv1")
                (base / left).parent.mkdir(parents=True, exist_ok=True)
                (base / left).write_bytes(b"x")
                r = self.stock("cv1", base)
                self.assertEqual(r.returncode, 1, left)
                shutil.rmtree(base)

    def test_a_key_that_is_not_the_sample_key_fails(self):
        base = self.copy("cv1")
        cfg = base / FILES[0]
        text = cfg.read_text()
        cfg.write_text(re.sub(r'CONFIG_MCUBOOT_SIGNATURE_KEY_FILE="[^"]*"', 'CONFIG_MCUBOOT_SIGNATURE_KEY_FILE="/keys/other-key.pem"', text))
        r = self.stock("cv1", base)
        self.assertEqual(r.returncode, 1)
        self.assertIn("root-rsa-2048.pem", r.stdout)

    def test_a_hardware_counter_fails(self):
        base = self.copy("clip")
        with (base / FILES[0]).open("a") as f:
            f.write("CONFIG_MCUBOOT_HW_DOWNGRADE_PREVENTION=y\n")
        r = self.stock("clip", base)
        self.assertEqual(r.returncode, 1)
        self.assertIn("counter", r.stdout)

    def test_a_missing_debug_port_lock_fails(self):
        for board in ("cv1", "clip"):
            for cfg, line in ((FILES[0], "CONFIG_NRF_APPROTECT_LOCK=y"), (FILES[0], "CONFIG_NRF_SECURE_APPROTECT_LOCK=y"), (FILES[4], "CONFIG_NRF_APPROTECT_LOCK=y")):
                with self.subTest(board=board, file=cfg, line=line):
                    base = self.copy(board)
                    self.edit(base / cfg, line, f"# {line[:-2]} is not set")
                    r = self.release(board)
                    self.assertEqual(r.returncode, 1, r.stdout)
                    self.assertIn(line, r.stdout)
                    shutil.rmtree(base)

    def test_a_bootloader_of_ours_fails_the_release_check(self):
        base = self.copy("cv1")
        (base / "b0" / "zephyr").mkdir(parents=True)
        (base / "b0" / "zephyr" / "zephyr.elf").write_bytes(b"x")
        r = self.release("cv1")
        self.assertEqual(r.returncode, 1)
        self.assertIn("bootloader of ours", r.stdout)

    def test_the_cv1_must_have_the_bluetooth_and_cable_doors_and_no_other_transport(self):
        base = self.copy("cv1")
        with (base / FILES[0]).open("a") as f:
            f.write("CONFIG_MCUMGR_TRANSPORT_UDP=y\n")
        r = self.release("cv1")
        self.assertEqual(r.returncode, 1)
        self.assertIn("MCUMGR_TRANSPORT_UDP", r.stdout)


if __name__ == "__main__":
    unittest.main()

"""Signed images of the CV1 and the Clip on the stock bootloader (overwrite only), and what MCUboot's own code does with them (docs/update-tests.md).

The images are made by imgtool with the numbers of each board's build (tools/bootsim/mfimg.py). The judge is MCUboot's bootutil C code, compiled into
mfbootsim (tools/bootsim) and run on the board's flash layout in a flash simulator. Nothing here reimplements a check: an image is refused when
bootutil refuses it, and the proof is that the running image, byte for byte, is still in its slot afterwards.

Run (about 3 minutes; the first run also builds mfbootsim):  ~/ncs/venv-3.3.0/bin/python -m unittest discover -s tools/tests -p 'test_update_images.py'
Working files go under ~/.cache/mf-test (never /tmp). Keys: MCUboot's public sample key where an image must be accepted, throwaway keys made per run
where it must not; no key of ours."""

import hashlib
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "bootsim"))
import mfimg  # noqa: E402

BASE = Path.home() / ".cache" / "mf-test"


def setUpModule():
    if not all((mfimg.BIN / f"mfbootsim-{n}").exists() for n in ("cv1stock", "clipstock")):
        subprocess.run([str(HERE.parent / "bootsim" / "build")], check=True)


def sha(b: bytes) -> str:
    return hashlib.sha256(b).hexdigest()


def body(seed: int, n: int) -> bytes:
    import random

    return random.Random(seed).randbytes(n)


class Case(unittest.TestCase):
    def setUp(self):
        BASE.mkdir(parents=True, exist_ok=True)
        self.tmp = Path(tempfile.mkdtemp(dir=BASE))
        self.addCleanup(shutil.rmtree, self.tmp, True)

    def img(self, board, version, name, part=0, key=None, size=None, seed=1, **kw) -> Path:
        n = size or (0x7000 if part == 0 else 0x4000)
        return mfimg.sign(board, version, self.tmp / name, part=part, key=key, work=self.tmp, raw_bytes=body(seed + part * 100, n), **kw)

    def rig(self, board, new_version="0.2.0", old_version="0.1.0", mark="test", **new):
        """A board with the old image in the primary slot of every image and the new one uploaded to the secondary slots and marked pending."""
        b = mfimg.BOARDS[board]
        sim = mfimg.Sim(b.layout, self.tmp / f"state-{board}")
        sim.init()
        self.old, self.new = [], []
        for part in range(len(b.parts)):
            o = self.img(board, old_version, f"old{part}.bin", part=part, seed=1)
            n = self.img(board, new_version, f"new{part}.bin", part=part, seed=2, **new)
            sim.put(f"primary{part}", o)
            if b.layout == "nativeoffset":
                # swap using offset: the image waits one sector into the second slot (4096 bytes, the sector size of nativesim's flash)
                up = self.tmp / f"up{part}.bin"
                up.write_bytes(b"\xff" * 4096 + n.read_bytes())
                sim.put(f"secondary{part}", up)
            else:
                sim.put(f"secondary{part}", n)
            self.old.append(o.read_bytes())
            self.new.append(n.read_bytes())
        if mark:
            # NCSDK-34106: the network core image is marked first, the application last. Marked the other way round, NCS's MCUboot
            # activates the application image and skips the network core image. This is the order the relay's update flow must use too.
            for part in reversed(range(len(b.parts))):
                # The network core image of the CV1 and the Clip is always installed for good: NCS warns that reverting it can brick the board (the
                # copy into the radio's own flash cannot be undone), so only the application is ever on trial.
                how = "perm" if part >= 1 and mark == "test" else mark
                self.assertEqual(sim.mark(f"secondary{part}", how)["rc"], 0)
        self.sim = sim
        return sim

    def hash_len(self):
        out = {}
        for part in range(len(self.old)):
            out[f"primary{part}"] = max(len(self.old[part]), len(self.new[part]))
            out[f"secondary{part}"] = max(len(self.old[part]), len(self.new[part]))
        return out

    def primary(self, part=0, sim=None) -> bytes:
        sim = sim or self.sim
        n = len(self.old[part])
        data = sim.dump(f"primary{part}", self.tmp / "dump.bin")
        return data[:n]



# ----------------------------------------------------------------------------------------------------------------------------------------------
# a bad image is refused and the running image stays

REFUSED = ["wrong_key", "ecdsa_key", "unsigned", "corrupt_payload", "corrupt_signature", "truncated_half", "truncated_tlv"]


def bad_variants(case: Case, board: str, part: int):
    """Candidate files for the secondary slot, each wrong in one way. All carry the version 0.2.0 so that only the damage can make bootutil refuse them."""
    other = case.tmp / "other.pem"
    mfimg.make_key(other, "rsa-2048")
    ec = case.tmp / "ec.pem"
    mfimg.make_key(ec, "ecdsa-p256")
    good = case.img(board, "0.2.0", "cand.bin", part=part, seed=2).read_bytes()
    h = mfimg.header(good)
    body_off = h["hdr_size"] + 100
    tlv_off = h["hdr_size"] + h["img_size"]
    flip = lambda b, i: b[:i] + bytes([b[i] ^ 0x40]) + b[i + 1 :]
    return {
        "wrong_key": case.img(board, "0.2.0", "wk.bin", part=part, key=other, seed=2).read_bytes(),
        "ecdsa_key": case.img(board, "0.2.0", "ec.bin", part=part, key=ec, seed=2).read_bytes(),
        "unsigned": case.img(board, "0.2.0", "us.bin", part=part, unsigned=True, seed=2).read_bytes(),
        "corrupt_payload": flip(good, body_off),
        "corrupt_signature": flip(good, len(good) - 40),
        "truncated_half": good[: len(good) // 2],
        "truncated_tlv": good[: tlv_off + 30],
    }



# ----------------------------------------------------------------------------------------------------------------------------------------------
# the Standard builds of the CV1 and the Clip on the bootloader the board ships with (docs/stock-bootloaders.md): overwrite only, RSA-2048 with MCUboot's public
# sample key, no counter, no revert. The simulated bootloaders are mfbootsim-cv1stock (Omi's, with the software downgrade check) and mfbootsim-clipstock (Seeed's).

STOCK = ("cv1stock", "clipstock")
SAMPLE_KEY_SHA256 = "fc5701dc6135e1323847bdc40f04d2e5bee5833b23c29f93593d00018cfa9994"  # SHA-256 of the public RSA key that Omi's MCUboot (docs/cv1-bootloader.md) embeds
TLV_SHA256, TLV_KEYHASH, TLV_RSA2048_PSS, TLV_SEC_CNT = 0x10, 0x01, 0x20, 0x50


def tlvs(data: bytes) -> list[int]:
    """The types of the TLVs of a signed image (protected ones first, then the unprotected area)."""
    h = mfimg.header(data[:32])
    off = h["hdr_size"] + h["img_size"]
    types = []
    end = len(data)
    while off + 4 <= end:
        magic, total = struct.unpack("<HH", data[off : off + 4])
        if magic not in (0x6907, 0x6908):
            break
        pos = off + 4
        while pos + 4 <= off + total:
            t, ln = struct.unpack("<BxH", data[pos : pos + 4])
            types.append(t)
            pos += 4 + ln
        off += total
    return types


class StockImages(Case):
    def test_every_signed_image_a_build_leaves_carries_the_version_of_the_firmware(self):
        """The server confirms an update by comparing the recorder's fw_version with the image header: 0.0.0 on a built image meant nothing could confirm."""
        kconfig = (HERE.parent.parent / "ports" / "zephyr" / "Kconfig").read_text()
        want = re.search(r'config MF_FW_VERSION\n\tstring[^\n]*\n\tdefault "([^"]+)"', kconfig).group(1)
        seen = 0
        for name in ("cv1", "clip"):
            for rel in ("app/zephyr/zephyr.signed.bin", "signed_by_mcuboot_and_b0_ipc_radio.bin"):
                p = mfimg.OUT / name / rel
                if p.exists():
                    seen += 1
                    with self.subTest(image=f"{name}/{rel}"):
                        self.assertEqual(mfimg.header(p)["version"], want)
        if not seen:
            self.skipTest("no build of cv1 or clip (tools/mfb cv1, tools/mfb clip)")

    def test_the_build_number_of_the_header_tells_a_beta_from_the_stable_release_of_the_same_version(self):
        """tools/fw_version.py: stable X.Y.Z is imgtool's X.Y.Z+0, a beta X.Y.Z-beta.N is X.Y.Z+N. The two images have the same version, a different build number and a
        different hash, which is what the server keeps them apart by."""
        sys.path.insert(0, str(HERE.parent))
        import fw_version

        stable = self.img("cv1stock", fw_version.imgtool_version("4.1.0"), "stable.bin")
        beta = self.img("cv1stock", fw_version.imgtool_version("4.1.0-beta.2"), "beta.bin")
        hs, hb = mfimg.header(stable), mfimg.header(beta)
        self.assertEqual((hs["version"], hs["build"]), ("4.1.0", 0))
        self.assertEqual((hb["version"], hb["build"]), ("4.1.0", 2))
        self.assertNotEqual(sha(stable.read_bytes()), sha(beta.read_bytes()))
        plain = self.img("cv1stock", "4.1.0", "plain.bin")
        self.assertEqual(mfimg.header(plain)["build"], 0, "an image built with no MF_RELEASE is a stable one")

    def test_one_version_for_a_board_build_and_it_is_4_0_0(self):
        """CONFIG_MF_FW_VERSION (ports/zephyr/Kconfig) is the one source: the application image, the capability record's fw_version and the network core image all
        carry it. The radio image's sysbuild setting cannot read Kconfig, so this test keeps the two equal. 4.0.0 is above the 3.2.0 the firmware inherits."""
        root = HERE.parent.parent
        kconfig = (root / "ports" / "zephyr" / "Kconfig").read_text()
        want = re.search(r'config MF_FW_VERSION\n\tstring[^\n]*\n\tdefault "([^"]+)"', kconfig).group(1)
        self.assertEqual(want, "4.0.0")
        self.assertIn("default MF_FW_VERSION", kconfig.split("config MCUBOOT_IMGTOOL_SIGN_VERSION")[1].split("\n\n")[0])
        for board in ("omi_cv1", "respeaker_clip"):
            conf = (root / "boards" / board / "sysbuild" / "sysbuild.conf").read_text()
            self.assertEqual(re.search(r'^SB_CONFIG_SECURE_BOOT_MCUBOOT_VERSION="([^"]+)"', conf, re.M).group(1), want, board)

    def test_the_sample_key_is_the_one_the_stock_bootloaders_embed(self):
        der = subprocess.run(["openssl", "rsa", "-in", str(mfimg.SAMPLE_KEY), "-RSAPublicKey_out", "-outform", "DER"], capture_output=True, check=True).stdout
        self.assertEqual(sha(der), SAMPLE_KEY_SHA256)
        clip_key = mfimg.MCUBOOT.parent.parent / "modules" / "respeaker_clip" / "boards" / "seeed" / "clip" / "sysbuild" / "root-rsa-2048.pem"
        if clip_key.exists():
            self.assertEqual(clip_key.read_bytes(), mfimg.SAMPLE_KEY.read_bytes(), "Seeed's key is the sample key")

    def test_a_standard_image_has_the_header_and_the_tlvs_the_stock_bootloader_reads(self):
        for board in STOCK:
            for part in range(2):
                with self.subTest(board=board, part=part):
                    img = self.img(board, "4.0.0", f"{board}{part}.bin", part=part).read_bytes()
                    h = mfimg.header(img)
                    self.assertEqual((h["ok"], h["hdr_size"], h["protected_tlv"], h["version"]), (True, 0x200, 0, "4.0.0"))
                    t = tlvs(img)
                    self.assertEqual(sorted(t), sorted([TLV_SHA256, TLV_KEYHASH, TLV_RSA2048_PSS]), "hash, key hash, RSA-2048 PSS signature: nothing else, and no counter")

    def test_what_this_module_signs_is_what_the_standard_build_signs(self):
        compared = 0
        for board, folder in (("cv1stock", "cv1"), ("clipstock", "clip")):
            for part, rel in ((0, "app/zephyr/zephyr.signed.bin"), (1, "signed_by_mcuboot_and_b0_ipc_radio.bin")):
                built = mfimg.OUT / folder / rel
                raw = mfimg.OUT / mfimg.BOARDS[board].parts[part].raw
                if not built.exists() or not raw.exists() or mfimg.header(built)["flags"] & 0x4:
                    continue
                compared += 1
                with self.subTest(board=board, part=part):
                    mine = mfimg.sign(board, mfimg.header(built)["version"], self.tmp / f"{board}{part}.bin", part=part, work=self.tmp, raw_bytes=raw.read_bytes())
                    hb, hm = mfimg.header(built), mfimg.header(mine)
                    self.assertEqual(hb, hm)
                    n = hb["hdr_size"] + hb["img_size"]
                    self.assertEqual(built.read_bytes()[:n], mine.read_bytes()[:n])
                    self.assertEqual(sorted(tlvs(built.read_bytes())), sorted([TLV_SHA256, TLV_KEYHASH, TLV_RSA2048_PSS]))
        self.assertGreaterEqual(compared, 2, "tools/mfb cv1 and tools/mfb clip leave the signed images this test compares with")

    def test_a_standard_build_has_no_bootloader(self):
        for folder in ("cv1", "clip"):
            base = mfimg.OUT / folder
            if not (base / "app" / "zephyr" / ".config").exists():
                continue
            with self.subTest(image=folder):
                self.assertEqual(sorted(p.name for p in (base / "mcuboot").rglob("zephyr.elf")), [], "no MCUboot was built")
                self.assertFalse((base / "merged.hex").exists(), "no merged.hex: it would hold a bootloader")
                self.assertTrue((base / "app" / "zephyr" / "zephyr.signed.bin").exists())
                self.assertTrue((base / "dfu_application.zip").exists())


class StockUpdate(Case):
    """The update path of a Standard board: the app's SMP upload fills the second slots, the stock MCUboot copies them over the first slots at the next start."""

    def test_both_images_are_copied_and_stay_for_a_test_mark_and_a_permanent_mark(self):
        for board in STOCK:
            for mark in ("test", "perm"):
                with self.subTest(board=board, mark=mark):
                    sim = self.rig(board, mark=mark)
                    self.assertEqual(sim.boot()["outcome"], "booted")
                    self.assertEqual(self.primary(0, sim), self.new[0])
                    self.assertEqual(self.primary(1, sim), self.new[1])

    def test_there_is_no_revert_an_image_that_never_confirms_stays(self):
        for board in STOCK:
            with self.subTest(board=board):
                sim = self.rig(board)
                sim.boot()
                sim.boot()
                sim.boot()
                self.assertEqual(self.primary(0, sim), self.new[0], "overwrite only: nothing puts the old image back")
                self.assertNotEqual(self.primary(0, sim), self.old[0])

    def test_an_update_nobody_marked_is_not_installed(self):
        for board in STOCK:
            with self.subTest(board=board):
                sim = self.rig(board, mark=None)
                sim.boot()
                self.assertEqual(self.primary(0, sim), self.old[0])

    def test_the_cv1_refuses_an_older_version_and_the_clip_does_not(self):
        """Omi's MCUboot has MCUBOOT_DOWNGRADE_PREVENTION (docs/stock-bootloaders.md); Seeed's has not. The relay refuses an older image for both."""
        sim = self.rig("cv1stock", new_version="0.0.5")
        sim.boot()
        self.assertEqual(self.primary(0, sim), self.old[0])
        sim = self.rig("clipstock", new_version="0.0.5")
        sim.boot()
        self.assertEqual(self.primary(0, sim), self.new[0])

    def test_4_0_0_installs_over_the_inherited_3_2_0(self):
        for board in STOCK:
            with self.subTest(board=board):
                sim = self.rig(board, new_version="4.0.0", old_version="3.2.0")
                sim.boot()
                self.assertEqual(self.primary(0, sim), self.new[0])

    def test_bad_images_are_refused_and_the_running_image_stays(self):
        for board in STOCK:
            for part in (0, 1):
                variants = bad_variants(self, board, part)
                for name in REFUSED:
                    with self.subTest(board=board, image=part, damage=name):
                        sim = mfimg.Sim(mfimg.BOARDS[board].layout, self.tmp / f"s-{board}-{part}-{name}")
                        sim.init()
                        olds = []
                        for p in range(2):
                            o = self.img(board, "0.1.0", f"o{p}.bin", part=p, seed=1)
                            sim.put(f"primary{p}", o)
                            olds.append(o.read_bytes())
                        cand = self.tmp / f"cand-{name}.bin"
                        cand.write_bytes(variants[name])
                        sim.put(f"secondary{part}", cand)
                        sim.mark(f"secondary{part}", "test")
                        r = sim.boot()
                        for p in range(2):
                            got = sim.dump(f"primary{p}", self.tmp / "d.bin")[: len(olds[p])]
                            self.assertEqual(sha(got), sha(olds[p]), f"image {p} must be untouched after {name}")
                        self.assertEqual(r["outcome"], "booted")

    def test_with_4_kb_sectors_in_the_clips_external_flash_the_application_is_refused(self):
        """Seeed's slots are 0xea000 and 0xf0000. They are compatible when the external flash has 64 KB sectors (Seeed's map says so), and not when it has 4 KB ones.
        The sector size is not confirmed from a source: it needs a check on a board."""
        sim = self.rig("clipstock4k")
        sim.boot()
        self.assertEqual(self.primary(0, sim), self.old[0], "the application is not copied")
        self.assertEqual(self.primary(1, sim), self.new[1], "the radio image is")
        sim = self.rig("clipstock")
        sim.boot()
        self.assertEqual(self.primary(0, sim), self.new[0])


class StockPowerCut(Case):
    """A power cut after every flash operation of the copy (every 31st on the CV1, every 7th on the Clip, the first and last 40 all), then a normal boot, recovery:
    the new image runs in both slots. Then a cut that tears a write in half, and a cut inside the first words of the copy (the window of docs/stock-bootloaders.md)."""

    STEP = {"cv1stock": 31, "clipstock": 7}

    def landed(self, run, part):
        n = self.hash_len()[f"primary{part}"]
        return run["slots"][f"primary{part}"]["sha256"] == sha(self.new[part] + b"\xff" * (n - len(self.new[part])))

    def bad_runs(self, out):
        return [r.get("stop", r.get("first")) for r in out["runs"] if not (r["after"]["outcome"] == "booted" and all(self.landed(r, p) for p in range(2)))]

    def test_every_cut_of_the_copy_ends_on_the_new_image(self):
        for board in STOCK:
            with self.subTest(board=board):
                sim = self.rig(board)
                out = sim.sweep(step=self.STEP[board], **self.hash_len())
                self.assertGreater(len(out["runs"]), 100)
                self.assertEqual(self.bad_runs(out), [])

    def test_a_write_torn_in_half_does_not_change_that(self):
        for board in STOCK:
            with self.subTest(board=board):
                sim = self.rig(board)
                out = sim.sweep2(first=1700, second=1, torn=True, **self.hash_len())
                self.assertGreater(len(out["runs"]), 1000)
                self.assertEqual(self.bad_runs(out), [])

    def test_a_cut_inside_the_first_words_of_the_copy_leaves_the_cv1_without_an_image_and_the_clip_with_one(self):
        """The finding that Omi's own review makes (cv1 docs ota-bootstrap-contract.md, "Copy first 20 bytes"): the copy writes the header of the new image first. A cut after the
        first 4 to 20 bytes leaves a header whose version is still erased, which reads as the highest version. Omi's MCUboot has the downgrade check, so it erases the new image
        as an older one: no image boots, and the stock bootloader has no recovery. Seeed's MCUboot has no downgrade check and finishes the copy."""
        with mock.patch.dict(os.environ, {"MF_BOOTSIM_TORN_BYTES": "20"}):
            sim = self.rig("cv1stock")
            cv1 = self.bad_runs(sim.sweep2(first=1700, second=1, torn=True, **self.hash_len()))
            sim = self.rig("clipstock")
            clip = self.bad_runs(sim.sweep2(first=1700, second=1, torn=True, **self.hash_len()))
        self.assertGreaterEqual(len(cv1), 1, "the CV1's bootloader loses the image at a cut in the first words of the copy")
        self.assertEqual(clip, [])


if __name__ == "__main__":
    unittest.main()

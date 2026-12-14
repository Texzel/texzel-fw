"""tools/check_profile on made up builds: the hash, the id, and the hardware against the clusters. Nothing here builds or flashes.
Run:  ~/ncs/venv-3.3.0/bin/python -m unittest discover -s tools/tests -p 'test_profile.py'
Working files go under ~/.cache/mf-test (never /tmp)."""
import hashlib
import json
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
TOOL = HERE.parent / "check_profile"
BASE = Path.home() / ".cache" / "mf-test"


def run(*args):
    return subprocess.run([sys.executable, str(TOOL), *args], capture_output=True, text=True)


class Profile(unittest.TestCase):
    def setUp(self):
        BASE.mkdir(parents=True, exist_ok=True)
        self.tmp = Path(tempfile.mkdtemp(dir=BASE))
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.out, self.pdir = self.tmp / "out", self.tmp / "devices"
        (self.pdir / "omi").mkdir(parents=True)

    def build(self, dts_extra="", pid="omi/dk2", digest=""):
        z = self.out / "dk2" / "app" / "zephyr"
        z.mkdir(parents=True, exist_ok=True)
        (z / ".config").write_text(f'CONFIG_MF_PROFILE="{pid}"\nCONFIG_MF_PROFILE_HASH="{digest}"\n')
        (z / "zephyr.dts").write_text("/ {\n chosen {\n" + dts_extra + " };\n};\n")

    def profile(self, clusters):
        data = json.dumps({"id": "omi/dk2", "clusters": [{"name": c, "rev": 1} for c in clusters]}).encode()
        (self.pdir / "omi" / "dk2.json").write_bytes(data)
        return hashlib.sha256(data).hexdigest()

    def check(self, *extra):
        return run("dk2", "--profile-dir", str(self.pdir), "--out", str(self.out), *extra)

    def test_a_build_that_matches_its_profile_passes(self):
        self.build(digest=self.profile(["buttons", "audio.in"]))
        r = self.check()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_a_display_in_the_overlay_and_no_display_cluster_fails(self):
        self.build(dts_extra=" zephyr,display = &lcd;\n", digest=self.profile(["buttons"]))
        r = self.check()
        self.assertEqual(r.returncode, 1)
        self.assertIn("no `display` cluster", r.stdout)

    def test_a_display_cluster_and_no_display_in_the_overlay_fails(self):
        self.build(digest=self.profile(["display"]))
        r = self.check()
        self.assertEqual(r.returncode, 1)
        self.assertIn("overlay has no display", r.stdout)

    def test_a_changed_profile_file_fails_until_the_build_is_made_again(self):
        self.build(digest="0" * 64)
        self.profile(["buttons"])
        r = self.check()
        self.assertEqual(r.returncode, 1)
        self.assertIn("profile hash", r.stdout)

    def test_the_wrong_id_fails(self):
        self.build(pid="omi/other", digest=self.profile(["buttons"]))
        r = self.check()
        self.assertEqual(r.returncode, 1)
        self.assertIn("embeds profile 'omi/other'", r.stdout)

    def profile_sections(self, clusters=None, unconfirmed=None, absent=None):
        data = json.dumps({"id": "omi/dk2", "clusters": {c: {"rev": 1} for c in clusters or []},
                           "unconfirmed": {c: {"note": "x"} for c in unconfirmed or []}, "absent": absent or []}).encode()
        (self.pdir / "omi" / "dk2.json").write_bytes(data)
        return hashlib.sha256(data).hexdigest()

    def test_a_display_the_profile_lists_as_unconfirmed_is_a_warning(self):
        self.build(dts_extra=" zephyr,display = &lcd;\n", digest=self.profile_sections(["buttons"], unconfirmed=["display"]))
        r = self.check()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("unconfirmed", r.stdout)

    def test_a_display_the_profile_lists_as_absent_fails(self):
        self.build(dts_extra=" zephyr,display = &lcd;\n", digest=self.profile_sections(["buttons"], absent=["display"]))
        r = self.check()
        self.assertEqual(r.returncode, 1)
        self.assertIn("as absent", r.stdout)

    def test_no_profile_file_is_a_failure_only_with_require(self):
        self.build()
        self.assertEqual(self.check().returncode, 0)
        self.assertEqual(self.check("--require").returncode, 1)


if __name__ == "__main__":
    unittest.main()

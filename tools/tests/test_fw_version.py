"""The build number of a firmware image (tools/fw_version.py): stable +0, beta +N, so a beta and a stable release with the same X.Y.Z never collide on the server.

Run:  python3 -m unittest discover -s tools/tests -p 'test_fw_version.py'"""

import subprocess
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
TOOLS = HERE.parent
sys.path.insert(0, str(TOOLS))
import fw_version  # noqa: E402


class BuildNumber(unittest.TestCase):
    def test_a_stable_release_has_build_0_and_a_beta_has_its_own_number(self):
        self.assertEqual(fw_version.parse("4.1.0"), ("4.1.0", 0))
        self.assertEqual(fw_version.parse("4.1.0-beta.1"), ("4.1.0", 1))
        self.assertEqual(fw_version.parse("4.1.0-beta.12"), ("4.1.0", 12))
        self.assertEqual(fw_version.imgtool_version("4.1.0"), "4.1.0+0")
        self.assertEqual(fw_version.imgtool_version("4.1.0-beta.2"), "4.1.0+2")

    def test_a_beta_and_a_stable_release_of_the_same_version_never_share_a_build_number(self):
        for n in range(1, 50):
            self.assertNotEqual(fw_version.parse(f"4.1.0-beta.{n}")[1], fw_version.parse("4.1.0")[1])

    def test_other_forms_are_refused(self):
        for bad in ("4.1", "4.1.0-beta.0", "4.1.0-dev.1", "4.1.0-rc.1", "v4.1.0", "4.1.0+1", "4.1.0-beta.", ""):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                fw_version.parse(bad)

    def test_the_lines_for_a_build_keep_the_recorder_version_plain(self):
        """The capability record says X.Y.Z (the recorder never sees the build number); the image header and the network core image say X.Y.Z+B."""
        self.assertEqual(fw_version.app_conf("4.1.0-beta.2"), 'CONFIG_MF_FW_VERSION="4.1.0"\nCONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION="4.1.0+2"\n')
        self.assertEqual(fw_version.sysbuild_conf("4.1.0-beta.2"), 'SB_CONFIG_SECURE_BOOT_MCUBOOT_VERSION="4.1.0+2"\n')
        self.assertEqual(fw_version.app_conf("4.0.0"), 'CONFIG_MF_FW_VERSION="4.0.0"\nCONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION="4.0.0+0"\n')

    def test_the_command_line_prints_and_refuses(self):
        run = lambda *a: subprocess.run([sys.executable, str(TOOLS / "fw_version.py"), *a], capture_output=True, text=True)  # noqa: E731
        self.assertEqual(run("imgtool", "4.1.0-beta.3").stdout, "4.1.0+3\n")
        bad = run("imgtool", "4.1.0-beta.0")
        self.assertEqual(bad.returncode, 2)
        self.assertIn("beta number", bad.stderr)
        self.assertEqual(run("bogus", "4.1.0").returncode, 2)

    def test_mfb_hands_the_lines_to_the_build_when_a_release_is_named(self):
        text = (TOOLS / "mfb").read_text()
        self.assertIn("MF_RELEASE", text)
        self.assertIn('fw_version.py" app', text)
        self.assertIn('fw_version.py" sysbuild', text)


if __name__ == "__main__":
    unittest.main()

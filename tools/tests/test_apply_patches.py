"""tools/apply_patches: applying twice is a no-op, a module that changed under the patch fails loudly, and a module that upstream
fixed itself is reported as unneeded. Each test builds a small git repository as the "module" and a patch for it, in a scratch folder under
~/.cache (nothing goes in /tmp)."""
import os
import shutil
import subprocess
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPT = os.path.join(HERE, "..", "apply_patches")
REAL_PATCHES = os.path.join(HERE, "..", "..", "patches")
HARD = "#define SLEEP_MODE 0\n"
FIXED = "#ifdef USE_SLEEP\n#define SLEEP_MODE 1\n#else\n#define SLEEP_MODE 0\n#endif\n"


def git(cwd, *args):
    return subprocess.run(["git", "-C", cwd, *args], check=True, capture_output=True, text=True).stdout


class Patches(unittest.TestCase):
    def setUp(self):
        base = os.path.expanduser("~/.cache/mf-test")
        os.makedirs(base, exist_ok=True)
        self.tmp = tempfile.mkdtemp(dir=base)
        self.ws = os.path.join(self.tmp, "ws")
        self.repo = os.path.join(self.ws, "mod")
        self.patches = os.path.join(self.tmp, "patches")
        os.makedirs(self.repo)
        os.makedirs(os.path.join(self.patches, "mod"))
        git(self.repo, "init", "-q")
        git(self.repo, "config", "user.email", "t@example.invalid")
        git(self.repo, "config", "user.name", "t")
        self.write("bt.h", "// header\n" + HARD)
        git(self.repo, "add", "bt.h")
        git(self.repo, "commit", "-q", "-m", "base")
        rev = git(self.repo, "rev-parse", "HEAD").strip()
        self.write("bt.h", "// header\n" + FIXED)
        diff = git(self.repo, "diff")
        git(self.repo, "checkout", "-q", "bt.h")
        with open(os.path.join(self.patches, "mod", "0001-sleep.patch"), "w") as f:
            f.write(diff)
        with open(os.path.join(self.patches, "mod", "manifest"), "w") as f:
            f.write("workspace=esp\npath=mod\nrevision=%s\npatch=0001-sleep.patch|bt.h|%s\n" % (rev, HARD.strip()))

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def write(self, name, text):
        with open(os.path.join(self.repo, name), "w") as f:
            f.write(text)

    def read(self, name):
        with open(os.path.join(self.repo, name)) as f:
            return f.read()

    def run_script(self, module="mod"):
        env = dict(os.environ, MF_PATCH_DIR=self.patches, MF_ESP_WS=self.ws)
        return subprocess.run([SCRIPT, module], env=env, capture_output=True, text=True)

    def test_applies_then_second_run_is_a_no_op(self):
        first = self.run_script()
        self.assertEqual(first.returncode, 0, first.stdout + first.stderr)
        self.assertIn("applied: 0001-sleep.patch", first.stdout)
        self.assertEqual(self.read("bt.h"), "// header\n" + FIXED)
        second = self.run_script()
        self.assertEqual(second.returncode, 0, second.stdout + second.stderr)
        self.assertIn("already applied: 0001-sleep.patch", second.stdout)
        self.assertEqual(self.read("bt.h"), "// header\n" + FIXED)

    def test_a_module_that_changed_under_the_patch_fails_loudly(self):
        self.write("bt.h", "// something else\n#define SLEEP_MODE 0 // tweaked, so the patch's context no longer matches\n")
        r = self.run_script()
        self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
        self.assertIn("FAIL 0001-sleep.patch", r.stdout)

    def test_upstream_already_fixed_is_reported_unneeded(self):
        self.write("bt.h", "// header\n#define SLEEP_MODE CONFIG_UPSTREAM_SLEEP\n// their own Kconfig\n")
        r = self.run_script()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("UNNEEDED: 0001-sleep.patch", r.stdout)
        self.assertNotIn("USE_SLEEP", self.read("bt.h"), "an unneeded patch is not applied")

    def test_missing_checkout_and_manifest_are_errors(self):
        shutil.rmtree(os.path.join(self.repo, ".git"))
        self.assertEqual(self.run_script().returncode, 2)
        self.assertEqual(self.run_script("nonexistent").returncode, 2)

    def test_the_real_manifests_name_their_files(self):
        for module in sorted(os.listdir(REAL_PATCHES)):
            with open(os.path.join(REAL_PATCHES, module, "manifest")) as f:
                names = [ln.strip().split("=", 1)[1].split("|")[0] for ln in f if ln.startswith("patch=")]
            self.assertTrue(names, module)
            for n in names:
                self.assertTrue(os.path.exists(os.path.join(REAL_PATCHES, module, n)), "%s/%s" % (module, n))


if __name__ == "__main__":
    unittest.main()

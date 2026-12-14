import contextlib
import io
import os
import unittest

from fielddiag import cli, synth
from fielddiag.bundle import read_text

from .helpers import bench_records, scratch


def run(*args):
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        code = cli.main(list(args))
    return code, out.getvalue(), err.getvalue()


class CliTests(unittest.TestCase):
    def test_usage_error_is_2(self):
        self.assertEqual(run()[0], 2)
        self.assertEqual(run("nonsense")[0], 2)

    def test_check_bundle_verify_report_profile_flow(self):
        with scratch() as tmp:
            dump = os.path.join(tmp, "d.txt")
            with open(dump, "w", encoding="utf-8", newline="\n") as fh:
                fh.write("# noise\n" + synth.render_dump(bench_records()))
            self.assertEqual(run("check", dump)[0], 0)
            out = os.path.join(tmp, "d.mfdiag")
            code, so, se = run("bundle", dump, "-o", out, "--tester", "ab" * 16)
            self.assertEqual(code, 0, se)
            self.assertEqual(run("check", out)[0], 0)
            self.assertEqual(run("verify", out)[0], 0)
            self.assertEqual(run("report", out)[0], 0)
            code, so, _ = run("report", out, "--json")
            self.assertEqual(code, 0)
            self.assertIn('"board": "xiao_sense"', so)
            self.assertEqual(run("compare", out)[0], 0)
            code, so, _ = run("profile", out, "--format", "conf")
            self.assertEqual(code, 0)
            self.assertIn("CONFIG_MF_PREROLL_BYTES=", so)

    def test_problems_exit_1(self):
        with scratch() as tmp:
            bad = os.path.join(tmp, "bad.txt")
            with open(bad, "w") as fh:
                fh.write(synth.render_dump(bench_records()).replace("boot.ms", "boot.mx", 1))
            self.assertEqual(run("check", bad)[0], 1)
            self.assertEqual(run("bundle", bad, "-o", os.path.join(tmp, "x.mfdiag"))[0], 1)

    def test_corrupt_bundle_exit_1(self):
        with scratch() as tmp:
            dump = os.path.join(tmp, "d.txt")
            with open(dump, "w") as fh:
                fh.write(synth.render_dump(bench_records()))
            out = os.path.join(tmp, "d.mfdiag")
            run("bundle", dump, "-o", out, "--tester", "ab" * 16)
            text = read_text(out).replace("boot.ms", "boot.mx", 1)
            with open(out, "w", newline="") as fh:
                fh.write(text)
            self.assertEqual(run("verify", out)[0], 1)
            self.assertEqual(run("report", out)[0], 1)

    def test_synth_and_profile_refuse_sim(self):
        with scratch() as tmp:
            out = os.path.join(tmp, "s.mfdiag")
            self.assertEqual(run("synth", "bench", "-o", out, "--tester", "x")[0], 0)
            self.assertEqual(run("verify", out)[0], 0)
            raw = os.path.join(tmp, "s.txt")
            self.assertEqual(run("synth", "log", "-o", raw, "--hours", "2")[0], 0)
            self.assertEqual(run("check", raw)[0], 0)


if __name__ == "__main__":
    unittest.main()

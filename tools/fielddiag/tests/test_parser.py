import re
import unittest

from fielddiag import synth
from fielddiag.parser import crc32_hex, dumps, fmt_number, parse_dump

from .helpers import bench_records


class DumpParsing(unittest.TestCase):
    def test_noise_and_progress_lines_are_ignored(self):
        recs = bench_records()
        text = synth.render_dump(recs)
        lines = text.split("\n")
        noisy = ["boot log line", "# progress 1"] + lines[:3] + ["# NEED tone", "<inf> noise"] + lines[3:] + ["tail"]
        d = parse_dump("\n".join(noisy))
        self.assertTrue(d.ok, d.errors)
        self.assertTrue(d.crc_ok)
        self.assertEqual(len(d.records), len(recs))
        self.assertEqual(d.warnings, [])

    def test_crlf_is_accepted(self):
        d = parse_dump(synth.render_dump(bench_records()).replace("\n", "\r\n"))
        self.assertTrue(d.ok, d.errors)

    def test_last_complete_dump_wins(self):
        first = bench_records(tester="a")
        second = bench_records(tester="b", seed=2)
        d = parse_dump(synth.render_dump(first) + "# between\n" + synth.render_dump(second))
        self.assertTrue(d.ok)
        self.assertEqual(d.records, second)
        self.assertTrue(any("2 dumps" in w for w in d.warnings))

    def test_cut_second_dump_falls_back_to_first(self):
        first = bench_records()
        cut = synth.render_dump(bench_records(seed=3)).split("MFDIAG-END")[0]
        d = parse_dump(synth.render_dump(first) + cut)
        self.assertTrue(d.ok)
        self.assertEqual(d.records, first)
        self.assertTrue(any("cut off" in w for w in d.warnings))

    def test_bad_crc_is_an_error(self):
        text = re.sub(r"crc=[0-9a-f]{8}", "crc=00000000", synth.render_dump(bench_records()))
        d = parse_dump(text)
        self.assertFalse(d.ok)
        self.assertFalse(d.crc_ok)
        self.assertTrue(any("crc" in e for e in d.errors))

    def test_changed_byte_breaks_crc(self):
        text = synth.render_dump(bench_records()).replace("mic.noise_dbfs", "mic.noise_dbfx", 1)
        self.assertFalse(parse_dump(text).crc_ok)

    def test_line_count_mismatch_is_an_error(self):
        text = re.sub(r"lines=\d+", "lines=3", synth.render_dump(bench_records()))
        d = parse_dump(text)
        self.assertTrue(any("line count" in e for e in d.errors))

    def test_run_without_done_is_a_warning_not_an_error(self):
        recs = bench_records()[:-1]
        d = parse_dump(synth.render_dump(recs))
        self.assertTrue(d.ok, d.errors)
        self.assertTrue(any("cut short" in w for w in d.warnings))

    def test_no_end_marker_is_an_error(self):
        text = synth.render_dump(bench_records()).split("MFDIAG-END")[0]
        d = parse_dump(text)
        self.assertFalse(d.ok)
        self.assertEqual(d.records, [])

    def test_no_dump_at_all(self):
        self.assertFalse(parse_dump("just noise\n").ok)

    def test_invalid_json_line_is_reported(self):
        lines = ["{not json}"]
        text = "MFDIAG-BEGIN 1\n{not json}\nMFDIAG-END crc=%s lines=1\n" % crc32_hex(b"{not json}\n")
        d = parse_dump(text)
        self.assertTrue(any("not valid JSON" in e for e in d.errors))

    def test_number_rule(self):
        self.assertEqual(fmt_number(100.0), "100")
        self.assertEqual(fmt_number(-71.2), "-71.2")
        self.assertEqual(fmt_number(1e-7), "0")
        self.assertEqual(dumps({"a": 1.0, "b": [True, None, "é"]}), '{"a":1,"b":[true,null,"é"]}')


if __name__ == "__main__":
    unittest.main()

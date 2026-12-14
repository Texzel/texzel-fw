import os
import re
import unittest

from fielddiag import bundle, synth
from fielddiag.parser import dumps, parse_bundle, parse_dump

from .helpers import CREATED, bench_records, scratch


class BundleTests(unittest.TestCase):
    def setUp(self):
        self.recs = bench_records()
        self.tester = "ab" * 16
        self.text = bundle.make_bundle(self.recs, self.tester, CREATED)

    def test_round_trip_gives_the_stripped_records(self):
        b = parse_bundle(self.text)
        expected = [dumps(r) for r in self.recs[1:]]
        self.assertEqual([dumps(r) for r in b.records], expected)
        self.assertEqual(b.errors, [])

    def test_layout_is_manifest_records_trailer(self):
        lines = self.text.split("\n")
        self.assertTrue(lines[0].startswith('{"k":"manifest","mfdiag":1,"kind":"bench","tester":"%s"' % self.tester))
        self.assertTrue(lines[-2].startswith('{"k":"trailer","lines":'))
        self.assertEqual(lines[-1], "")
        b = parse_bundle(self.text)
        self.assertEqual(b.manifest["created"], CREATED)
        self.assertEqual(b.manifest["opt"], {"clips": False})
        self.assertNotIn("k", b.manifest["source"])
        self.assertEqual(b.manifest["source"]["board"], "xiao_sense")
        self.assertEqual(b.trailer["lines"], len(lines) - 2)

    def test_verify_accepts_a_good_bundle(self):
        self.assertEqual(bundle.verify_bundle(self.text), [])

    def test_trailer_corruption_is_detected(self):
        bad_crc = re.sub(r'"crc32":"[0-9a-f]{8}"', '"crc32":"00000000"', self.text)
        self.assertTrue(any("crc" in e for e in bundle.verify_bundle(bad_crc)))
        bad_lines = re.sub(r'"lines":\d+', '"lines":3', self.text)
        self.assertTrue(bundle.verify_bundle(bad_lines))

    def test_record_corruption_is_detected(self):
        self.assertTrue(bundle.verify_bundle(self.text.replace("boot.ms", "boot.mx", 1)))

    def test_missing_trailer_and_truncation_are_detected(self):
        lines = self.text.rstrip("\n").split("\n")
        self.assertTrue(bundle.verify_bundle("\n".join(lines[:-1]) + "\n"))
        self.assertTrue(bundle.verify_bundle(self.text[:-5]))
        self.assertTrue(bundle.verify_bundle(""))

    def test_random_tester_ids_are_32_hex_and_differ(self):
        a, b = bundle.new_tester_id(), bundle.new_tester_id()
        self.assertRegex(a, r"^[0-9a-f]{32}$")
        self.assertRegex(b, r"^[0-9a-f]{32}$")
        self.assertNotEqual(a, b)

    def test_tester_id_file_is_created_and_reused(self):
        with scratch() as tmp:
            first = bundle.get_tester_id(home=tmp)
            self.assertRegex(first, r"^[0-9a-f]{32}$")
            self.assertEqual(bundle.get_tester_id(home=tmp), first)
            self.assertTrue(os.path.exists(os.path.join(tmp, "tester_id")))
            self.assertEqual(bundle.get_tester_id("CD" * 16, home=tmp), "cd" * 16)
            with self.assertRaises(ValueError):
                bundle.get_tester_id("not an id", home=tmp)

    def test_tester_home_follows_the_environment(self):
        with scratch() as tmp:
            old = os.environ.get("FIELDDIAG_HOME")
            os.environ["FIELDDIAG_HOME"] = tmp
            try:
                self.assertEqual(str(bundle.tester_home()), tmp)
            finally:
                if old is None:
                    del os.environ["FIELDDIAG_HOME"]
                else:
                    os.environ["FIELDDIAG_HOME"] = old

    def test_created_defaults_to_a_utc_date(self):
        text = bundle.make_bundle(self.recs, self.tester)
        self.assertRegex(parse_bundle(text).manifest["created"], r"^\d{4}-\d{2}-\d{2}$")

    def test_file_round_trip(self):
        with scratch() as tmp:
            path = os.path.join(tmp, "x.mfdiag")
            bundle.write_bundle(path, self.text)
            self.assertEqual(bundle.verify_bundle(bundle.read_text(path)), [])
            self.assertEqual(bundle.read_bundle(path).tester, self.tester)

    def test_dump_to_bundle_through_the_parser(self):
        d = parse_dump(synth.render_dump(self.recs))
        text = bundle.make_bundle(d.records, self.tester, CREATED)
        self.assertEqual(text, self.text)


if __name__ == "__main__":
    unittest.main()

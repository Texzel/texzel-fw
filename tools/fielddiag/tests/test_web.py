import json
import re
import shutil
import subprocess
import unittest

from fielddiag import synth
from fielddiag.bundle import make_bundle
from fielddiag.parser import parse_dump
from fielddiag.schemacheck import check, format_problem

from .helpers import CREATED, ROOT, hostile_records, scratch

WEB = ROOT / "web" / "bench"
NODE = shutil.which("node")


class PageFiles(unittest.TestCase):
    def test_files_exist(self):
        for name in ("index.html", "index.html.in", "brand.js", "page.js", "mfdiag.js", "schema.js", "test_mfdiag.js"):
            self.assertTrue((WEB / name).is_file(), name)

    def test_index_loads_the_scripts_in_order(self):
        html = (WEB / "index.html").read_text(encoding="utf-8")
        found = re.findall(r'<script src="([^"]+)"', html)
        self.assertEqual(found, ["brand.js", "schema.js", "mfdiag.js", "page.js"])

    def test_page_uses_the_agreed_bluetooth_ids(self):
        js = (WEB / "page.js").read_text(encoding="utf-8")
        for slot in ("0201", "0202", "0203", "0204"):
            self.assertIn("'%s'" % slot, js)
        # the names it looks for come from the brand source (brand.js), not from this file
        self.assertIn("MF_BRAND.blePrefixes", js)

    def test_no_network_and_no_monospace(self):
        for name in ("index.html", "page.js", "mfdiag.js"):
            text = (WEB / name).read_text(encoding="utf-8")
            self.assertNotRegex(text, r"https?://(?!claude)", name) if name != "index.html" else None
            self.assertNotRegex(text.lower(), r"monospace|courier|consolas", name)
            self.assertNotIn("fetch(", text)
            self.assertNotIn("XMLHttpRequest", text)


@unittest.skipUnless(NODE, "node is not installed, skipping the JavaScript checks")
class NodeChecks(unittest.TestCase):
    def test_node_test_file_passes(self):
        run = subprocess.run([NODE, str(WEB / "test_mfdiag.js")], capture_output=True, text=True)
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)

    def node(self, *args):
        run = subprocess.run([NODE, str(WEB / "mfdiag.js")] + list(args), capture_output=True, text=True)
        self.assertEqual(run.returncode, 0, run.stderr)
        return run.stdout

    def compare(self, records, keep):
        tester = "5a" * 16
        with scratch() as tmp:
            path = tmp + "/dump.txt"
            with open(path, "w", encoding="utf-8", newline="\n") as fh:
                fh.write(synth.render_dump(records))
            args = ["bundle", path, tester, CREATED] + (["keepclips"] if keep else [])
            js = self.node(*args)
        py = make_bundle(parse_dump(synth.render_dump(records)).records, tester, CREATED, keep)
        self.assertEqual(js, py)
        return js

    def test_hostile_bundle_is_identical_byte_for_byte(self):
        self.compare(hostile_records(clips=False), False)
        self.compare(hostile_records(clips=True), False)
        text = self.compare(hostile_records(clips=True), True)
        self.assertIn('"k":"clip"', text)

    def test_synthetic_bundles_are_identical(self):
        self.compare(synth.synth_bench("xiao_sense", "t1", 3, synth.builtin_base("xiao_sense")), False)
        self.compare(synth.synth_log("xiao_sense", "t1", 3, 2), False)

    def test_odd_text_and_numbers_are_identical(self):
        recs = synth.builtin_base("xiao_sense")
        recs.insert(-1, {"k": "note", "text": 'quote " back \\ tab \t nl \n é 日本   ctrl \x01'})
        for r in recs:
            if r.get("name") == "mic.noise_dbfs":
                r["v"] = -71.2000004
            if r.get("name") == "boot.ms":
                r["v"] = 820.0
            if r.get("name") == "clock.drift_ppm":
                r["v"] = 0.0000001
        self.compare(recs, False)

    def test_both_checkers_report_the_same_problems(self):
        recs = hostile_records()
        recs[3]["surprise"] = 1
        recs[4]["u"] = "zz"
        recs = [r for r in recs if r.get("name") != "card.init_ms"]
        dump = synth.render_dump(recs)
        with scratch() as tmp:
            path = tmp + "/dump.txt"
            with open(path, "w", encoding="utf-8", newline="\n") as fh:
                fh.write(dump)
            js = json.loads(self.node("check", path))
        py = [format_problem(p) for p in check(parse_dump(dump).records)]
        self.assertTrue(py)
        self.assertEqual(js, py)


if __name__ == "__main__":
    unittest.main()

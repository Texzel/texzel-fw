import copy
import json
import re
import unittest

from fielddiag import gen_schema, synth
from fielddiag.bundle import make_bundle
from fielddiag.parser import parse_bundle
from fielddiag.schemacheck import check, load_schema

from .helpers import CREATED, ROOT, bench_records


def msgs(problems):
    return [p["msg"] for p in problems]


class SchemaCheck(unittest.TestCase):
    def setUp(self):
        self.recs = bench_records()

    def test_good_dump_passes(self):
        self.assertEqual(check(self.recs), [])

    def test_good_log_dump_passes(self):
        self.assertEqual(check(synth.synth_log("xiao_sense", "t", 1, 3)), [])

    def test_good_bundle_passes(self):
        b = parse_bundle(make_bundle(self.recs, "ab" * 16, CREATED))
        self.assertEqual(check(b.all_records), [])

    def test_unknown_field(self):
        self.recs[3]["surprise"] = 1
        p = check(self.recs)
        self.assertTrue(any("unknown field 'surprise'" in m for m in msgs(p)))
        self.assertEqual(p[0]["line"], 4)

    def test_unknown_nested_field_and_kind(self):
        self.recs[0]["caps"]["device_id"] = "x"
        self.assertTrue(any("caps.device_id" in m for m in msgs(check(self.recs))))
        self.recs.insert(2, {"k": "mystery"})
        self.assertTrue(any("unknown kind 'mystery'" in m for m in msgs(check(self.recs))))

    def test_out_of_range(self):
        for r in self.recs:
            if r.get("name") == "mic.noise_dbfs":
                r["v"] = 12.5
        self.assertTrue(any("mic.noise_dbfs" in m and "outside" in m for m in msgs(check(self.recs))))

    def test_wrong_unit(self):
        for r in self.recs:
            if r.get("name") == "boot.ms":
                r["u"] = "s"
        self.assertTrue(any("unit" in m for m in msgs(check(self.recs))))

    def test_stat_order(self):
        for r in self.recs:
            if r.get("name") == "opus.encode_us":
                r["min"], r["max"] = r["max"], r["min"]
        self.assertTrue(any("out of order" in m for m in msgs(check(self.recs))))

    def test_missing_hdr(self):
        self.assertTrue(any("hdr" in m for m in msgs(check(self.recs[1:]))))

    def test_second_hdr(self):
        self.recs.insert(3, copy.deepcopy(self.recs[0]))
        self.assertTrue(any("exactly one" in m for m in msgs(check(self.recs))))

    def test_missing_required_metric_but_skip_counts(self):
        without = [r for r in self.recs if r.get("name") != "card.init_ms"]
        self.assertTrue(any("'card.init_ms' is missing" in m for m in msgs(check(without))))
        skipped = [dict(k="skip", name="card.init_ms", why="no card") if r.get("name") == "card.init_ms" else r
                   for r in self.recs]
        self.assertEqual(check(skipped), [])

    def test_no_done_means_no_required_check(self):
        self.assertEqual(check([r for r in self.recs if r["k"] != "done" and r.get("name") != "card.init_ms"]), [])

    def test_done_must_be_last(self):
        self.recs.append({"k": "note", "text": "late"})
        self.assertTrue(any("done must be the last" in m for m in msgs(check(self.recs))))

    def test_bad_phase_name_and_enum(self):
        self.recs[1]["name"] = "nap"
        self.recs[0]["mcu"] = "z80"
        found = msgs(check(self.recs))
        self.assertTrue(any("'name' must be one of" in m for m in found))
        self.assertTrue(any("'mcu' must be one of" in m for m in found))

    def test_type_and_null(self):
        self.recs[1]["ms"] = "long"
        self.recs[1]["pct0"] = None
        self.recs[0]["board"] = None
        found = msgs(check(self.recs))
        self.assertTrue(any("'ms' must be an integer" in m for m in found))
        self.assertTrue(any("'board' must not be null" in m for m in found))
        self.assertFalse(any("pct0" in m for m in found))

    def test_log_record_in_bench_dump(self):
        self.recs.insert(2, {"k": "boot", "b": 1, "t": 0, "reset": "power"})
        self.assertTrue(any("does not belong" in m for m in msgs(check(self.recs))))

    def test_empty(self):
        self.assertTrue(check([]))


class SchemaFiles(unittest.TestCase):
    def test_every_record_kind_in_the_doc_has_an_entry(self):
        doc = (ROOT / "docs" / "diagnostics.md").read_text(encoding="utf-8")
        kinds = set(re.findall(r'"k":\s*"(\w+)"', doc))
        self.assertTrue({"hdr", "phase", "metric", "stat", "skip", "note", "done", "boot", "min", "conn",
                         "xfer", "clip", "manifest", "trailer"} <= kinds, kinds)
        missing = kinds - set(load_schema()["kinds"])
        self.assertEqual(missing, set())

    def test_schema_json_embeds_the_tsv(self):
        schema = json.loads(gen_schema.SCHEMA_JSON.read_text(encoding="utf-8"))
        self.assertEqual(schema["metrics"], gen_schema.read_tsv())
        self.assertEqual(len(schema["metrics"]), 33)

    def test_schema_js_matches_schema_json(self):
        schema = json.loads(gen_schema.SCHEMA_JSON.read_text(encoding="utf-8"))
        js = gen_schema.SCHEMA_JS.read_text(encoding="utf-8")
        self.assertEqual(js, gen_schema.render_js(schema), "run tools/fielddiag/gen_schema.py")

    def test_build_is_stable(self):
        schema = json.loads(gen_schema.SCHEMA_JSON.read_text(encoding="utf-8"))
        self.assertEqual(gen_schema.build(schema), schema)


if __name__ == "__main__":
    unittest.main()

"""Samples lost at a buffer restart, from the benchmark image to the schema, the bundle, the report and the profile.

The three captures in tests/fixtures/fielddiag are real runs of the benchmark image on native_sim with overruns injected into the
simulated microphone (`--audio_gaps`, ports/zephyr/sim/mf_sim_audio.c): none, one block, and seven gaps of 1, 2, 3, 5, 1, 2 and 4 blocks
(18 blocks of 320 samples, the longest 5 blocks), the last of them in the second time the microphone ran. The counts must be exact.
"""
import unittest

from fielddiag import profile, report
from fielddiag.bundle import make_bundle, verify_bundle
from fielddiag.parser import parse_bundle, parse_dump
from fielddiag.schemacheck import check

from .helpers import CREATED, ROOT, bench_records

FIXTURES = ROOT / "tests" / "fixtures" / "fielddiag"
NAMES = ("mic.lost_samples", "mic.gap_events", "mic.longest_gap_samples")
CASES = {
    "bench_sim.txt": (0, 0, 0),
    "bench_sim_gap1.txt": (320, 1, 320),
    "bench_sim_gaps.txt": (18 * 320, 7, 5 * 320),
}


def load(name):
    dump = parse_dump((FIXTURES / name).read_text(encoding="utf-8"))
    assert dump.ok, dump.errors
    return dump.records


def counts(records):
    got = {r["name"]: r["v"] for r in records if r.get("k") == "metric"}
    return tuple(got[n] for n in NAMES)


def bundle(name):
    return parse_bundle(make_bundle(load(name), "ab" * 16, CREATED))


class InjectedGaps(unittest.TestCase):
    def test_the_counts_are_exact_for_none_one_and_many(self):
        for name, want in CASES.items():
            with self.subTest(name):
                self.assertEqual(counts(load(name)), want)

    def test_every_capture_passes_the_schema(self):
        for name in CASES:
            with self.subTest(name):
                self.assertEqual(check(load(name)), [])

    def test_a_dump_without_the_metrics_is_refused(self):
        recs = [r for r in load("bench_sim.txt") if r.get("name") not in NAMES]
        msgs = [p["msg"] for p in check(recs)]
        for n in NAMES:
            self.assertTrue(any("required metric '%s' is missing" % n in m for m in msgs), n)

    def test_a_skip_with_a_reason_stands_in_for_the_metrics(self):
        recs = [r for r in load("bench_sim.txt") if r.get("name") not in NAMES]
        at = next(i for i, r in enumerate(recs) if r.get("k") == "done")
        for n in NAMES:
            recs.insert(at, {"k": "skip", "name": n, "why": "this board's audio port does not count lost samples"})
        self.assertEqual(check(recs), [])

    def test_an_impossible_count_is_refused(self):
        recs = load("bench_sim.txt")
        for r in recs:
            if r.get("name") == "mic.gap_events":
                r["v"] = -1
        self.assertTrue(any("mic.gap_events" in p["msg"] and "outside" in p["msg"] for p in check(recs)))

    def test_the_built_in_synthetic_dump_has_them(self):
        got = {r["name"] for r in bench_records() if r.get("k") == "metric"}
        self.assertTrue(set(NAMES) <= got)


class Carried(unittest.TestCase):
    def test_the_bundle_keeps_the_counts(self):
        for name, want in CASES.items():
            with self.subTest(name):
                text = make_bundle(load(name), "ab" * 16, CREATED)
                self.assertEqual(verify_bundle(text), [])
                self.assertEqual(counts(parse_bundle(text).records), want)

    def test_the_report_states_the_loss(self):
        rep = report.report([bundle("bench_sim_gaps.txt")])
        d = rep["bench"]["derived"]
        self.assertEqual((d["mic_lost_samples"], d["mic_gap_events"], d["mic_longest_gap_samples"], d["mic_longest_gap_ms"]),
                         (5760, 7, 1600, 100))
        self.assertIn("Audio path: 5760 samples lost (360 ms) in 7 gap(s), longest 1600 samples (100 ms)", report.format_text(rep))

    def test_a_clean_run_says_so(self):
        text = report.format_text(report.report([bundle("bench_sim.txt")]))
        self.assertIn("Audio path: 0 samples lost (0 ms) in 0 gap(s), longest 0 samples (0 ms)\n", text)

    def test_the_report_of_several_runs_shows_the_worst(self):
        rep = report.report([bundle("bench_sim.txt"), bundle("bench_sim_gap1.txt"), bundle("bench_sim_gaps.txt")])
        self.assertEqual(rep["bench"]["derived"]["mic_lost_samples"], 5760)

    def test_the_profile_warns_when_samples_were_lost(self):
        p = profile.build_profile([bundle("bench_sim_gaps.txt")], allow_sim=True)
        self.assertTrue(any("lost up to 5760 samples" in w for w in p["warnings"]), p["warnings"])
        entry = next(e for e in p["entries"] if e["key"] == "mic_lost_samples_worst")
        self.assertEqual(entry["value"], 5760)
        self.assertIn("longest gap 1600 samples (100 ms)", entry["basis"])
        self.assertIn("mic_lost_samples_worst = 5760", profile.format_conf(p))

    def test_the_profile_of_a_clean_run_has_no_warning(self):
        p = profile.build_profile([bundle("bench_sim.txt")], allow_sim=True)
        self.assertFalse([w for w in p["warnings"] if "audio path" in w])
        self.assertEqual(next(e for e in p["entries"] if e["key"] == "mic_lost_samples_worst")["value"], 0)


if __name__ == "__main__":
    unittest.main()

import json
import math
import random
import re
import statistics
import unittest

from fielddiag import compare, ppk2, profile, report, synth
from fielddiag.bundle import verify_bundle
from fielddiag.parser import parse_bundle
from fielddiag.schemacheck import check

from .helpers import CREATED, bench_bundle, bundle_of, scratch, set_metric

OUTLIER = "t4"
TESTERS_A = ["t1", "t2", "t3", "t4", "t5", "t6"]
TESTERS_B = ["u1", "u2", "u3"]
A, B = "xiao_sense", "dk2_board"


def plant(recs):
    set_metric(recs, "mic.tone_dbfs", -46.5)


def fleet(extra=()):
    bundles = []
    for i, t in enumerate(TESTERS_A):
        bundles.append(bench_bundle(A, t, seed=i + 1, mutate=plant if t == OUTLIER else None))
    bundles.append(bench_bundle(A, "t2", seed=99))          # a second run by one tester
    for i, t in enumerate(TESTERS_B):
        bundles.append(bench_bundle(B, t, seed=i + 1))
    return bundles + list(extra)


def board(bundles, name):
    return [b for b in bundles if b.board == name]


class SynthTests(unittest.TestCase):
    def test_deterministic_and_different(self):
        a = bench_bundle(A, "t1", 1).lines
        self.assertEqual(a, bench_bundle(A, "t1", 1).lines)
        self.assertNotEqual(a, bench_bundle(A, "t1", 2).lines)
        self.assertNotEqual(a, bench_bundle(A, "t2", 1).lines)
        self.assertNotEqual(a, bench_bundle(B, "t1", 1).lines)

    def test_valid_and_marked_synthetic(self):
        b = bench_bundle(A, "t1", 1)
        self.assertEqual(check(b.all_records), [])
        self.assertEqual(verify_bundle("\n".join(b.lines) + "\n"), [])
        self.assertTrue(any(r["k"] == "note" and "synthetic" in r["text"] for r in b.records))
        self.assertFalse(b.source["sim"])

    def test_boards_differ_in_a_metric(self):
        s = lambda name: report.scalar(report.bench_summary(bench_bundle(name, "t1", 1).records), "mic.tone_dbfs")
        self.assertNotEqual(s(A), s(B))

    def test_log_is_valid_and_has_a_watchdog(self):
        recs = synth.synth_log(A, "t1", 1, 3)
        self.assertEqual(check(recs), [])
        self.assertIn("watchdog", [r["reset"] for r in recs if r["k"] == "boot"])


class ReportTests(unittest.TestCase):
    def test_bench_report_phases_and_current(self):
        recs = synth.builtin_base(A)
        for r in recs:
            if r.get("name") == "idle":
                r["ma"] = 0.5
        rep = report.report([bundle_of(recs, "t1")])
        idle = next(p for p in rep["bench"]["phases"] if p["name"] == "idle")
        self.assertEqual(idle["mv_drop"], 6)
        self.assertEqual(idle["hours_per_100mah"], 200.0)
        self.assertEqual(idle["est_hours_from_mv"], 5.0)
        adv = next(p for p in rep["bench"]["phases"] if p["name"] == "adv")
        self.assertEqual(adv["est_confidence"], "low")
        self.assertEqual(rep["bench"]["derived"]["ram_headroom_kb"], 160)
        self.assertEqual(rep["bench"]["derived"]["stack_headroom_bytes"], 4096 - 2480)
        self.assertEqual(rep["bench"]["derived"]["mic_gain_to_target_db"], 1.5)
        text = report.format_text(rep)
        self.assertIn("Microphone", text)
        self.assertIn("per 100 mAh", text)
        json.dumps(rep)

    def test_report_refuses_two_boards(self):
        with self.assertRaises(report.ReportError):
            report.report(fleet())

    def test_log_report(self):
        recs = synth.synth_log(A, "t1", 1, 6)
        rep = report.report([bundle_of(recs, "t1")])["log"]
        self.assertEqual(rep["minutes"], 360)
        self.assertTrue(50 < rep["battery_hours"] < 110, rep["battery_hours"])
        self.assertEqual(rep["resets"], {"power": 1, "watchdog": 1})
        self.assertEqual(rep["abnormal_resets"], 1)
        self.assertEqual(rep["connections"], 3)
        self.assertEqual(rep["xfers"], 3)
        self.assertEqual(rep["xfer_bytes"], 3 * 524288)
        self.assertIsNone(rep["false_trigger_per_h"])
        self.assertIsNone(rep["miss_rate"])
        self.assertEqual(rep["labels"], "needs labels")
        self.assertIn("needs labels", report.format_text(report.report([bundle_of(recs, "t1")])))

    def test_charging_minutes_are_left_out_of_the_battery_slope(self):
        recs = synth.synth_log(A, "t1", 1, 6)
        for r in recs:
            if r["k"] == "min" and r["t"] > 3000 and r["b"] == 1:
                r["chg"] = 1
                r["pct"] = 100
        rep = report.report([bundle_of(recs, "t1")])["log"]
        self.assertTrue(50 < rep["battery_hours"] < 110, rep["battery_hours"])

    def test_labels_give_false_trigger_and_miss_rates(self):
        recs = synth.synth_log(A, "t1", 1, 1)[:1]
        recs.append({"k": "boot", "b": 1, "t": 0, "reset": "power"})
        trig = {60: 1, 180: 1, 240: 0, 300: 2, 420: 1}
        for t in range(60, 601, 60):
            recs.append({"k": "min", "b": 1, "t": t, "mv": 3900, "pct": 80, "chg": 0, "floor": -60.0,
                         "frames": 3000, "voiced": 10, "trig": trig.get(t, 0)})
        labels = [(1, 120.0, 300.0)]
        rep = report.report([bundle_of(recs, "t1")], labels)["log"]
        self.assertEqual(rep["speech_minutes"], 3)
        self.assertAlmostEqual(rep["miss_rate"], 1 / 3, places=3)
        self.assertAlmostEqual(rep["false_trigger_per_h"], 12.0, places=3)
        with scratch() as tmp:
            path = tmp + "/labels.csv"
            with open(path, "w") as fh:
                fh.write("boot,from_s,to_s\n1,120,300\n")
            self.assertEqual(report.read_labels(path), [(1, 120.0, 300.0)])


class CompareTests(unittest.TestCase):
    def test_outlier_is_flagged_for_its_metric(self):
        res = compare.compare(board(fleet(), A))
        row = res["boards"][A]["metrics"]["mic.tone_dbfs"]
        self.assertEqual([o["tester"] for o in row["outliers"]], [synth.tester_id(OUTLIER)])
        self.assertEqual(len(row["by_tester"]), 6)
        self.assertIsNone(res["across_boards"])
        self.assertIn("*", compare.format_text(res))

    def test_second_run_is_reduced_to_the_testers_median(self):
        res = compare.compare(board(fleet(), A))
        self.assertEqual(len(res["boards"][A]["testers"]), 6)

    def test_across_boards(self):
        res = compare.compare(fleet())
        self.assertEqual(set(res["boards"]), {A, B})
        self.assertEqual(set(res["across_boards"]["mic.tone_dbfs"]), {A, B})
        json.dumps(res)

    def test_modified_z_rules(self):
        med, out = compare.find_outliers({"a": 10, "b": 11, "c": 10.5, "d": 10.2, "e": 30})
        self.assertEqual([o["key"] for o in out], ["e"])
        med, out = compare.find_outliers({"a": 10, "b": 10, "c": 10, "d": 13})   # MAD 0, relative band
        self.assertEqual([o["key"] for o in out], ["d"])
        med, out = compare.find_outliers({"a": 10, "b": 10, "c": 10, "d": 11})
        self.assertEqual(out, [])
        self.assertEqual(compare.find_outliers({"a": 1, "b": 100})[1], [])


class ProfileTests(unittest.TestCase):
    def entries(self, prof):
        return {e["key"]: e for e in prof["entries"]}

    def test_outlier_flagged_excluded_and_basis(self):
        bundles = board(fleet(), A)
        prof = profile.build_profile(bundles)
        e = self.entries(prof)["mic_gain_db"]
        self.assertEqual(e["basis"], "median of 5 testers, 1 outlier excluded")
        self.assertEqual(e["confidence"], "high")
        self.assertEqual([o["tester"] for o in e["outliers"]], [synth.tester_id(OUTLIER)])
        self.assertEqual(e["outliers"][0]["metric"], "mic.tone_dbfs")
        tones = []
        for t in TESTERS_A:
            if t != OUTLIER:
                vals = [report.scalar(report.bench_summary(b.records), "mic.tone_dbfs")
                        for b in bundles if b.tester == synth.tester_id(t)]
                tones.append(statistics.median(vals))
        want = int(math.floor(-20 - statistics.median(tones) + 0.5))
        self.assertEqual(e["value"], want)
        self.assertEqual(e["target"], "CONFIG_MF_MIC_GAIN_DB")
        self.assertFalse(e["wired"])

    def test_rules(self):
        prof = profile.build_profile(board(fleet(), A))
        e = self.entries(prof)
        self.assertGreaterEqual(e["vad_threshold_db"]["value"], 9)
        self.assertLessEqual(e["vad_threshold_db"]["value"], 18)
        pre = e["preroll_bytes"]
        self.assertTrue(pre["wired"])
        self.assertEqual(pre["target"], "CONFIG_MF_PREROLL_BYTES")
        self.assertEqual(pre["value"] % 1024, 0)
        self.assertLessEqual(pre["value"], (256 - 96) // 8 * 1024)
        self.assertGreaterEqual(e["stall_buffer_ms"]["value"], 200)
        self.assertEqual(e["stall_buffer_ms"]["value"] % 20, 0)
        self.assertTrue(16 <= e["xfer_chunk_bytes"]["value"] <= 512)
        self.assertIn(e["adv_normal_ms"]["value"], (500, 1000, 1500))
        self.assertTrue(e["opus_cpu_pct_median"]["info"])
        self.assertIn("stack_headroom_bytes", e)
        json.dumps(prof)

    def test_exact_rules_on_the_unjittered_base(self):
        prof = profile.build_profile([bundle_of(synth.builtin_base(A), "t1")])
        e = self.entries(prof)
        self.assertEqual(e["mic_gain_db"]["value"], 2)             # -20 - (-21.5) = 1.5 rounds half up
        self.assertEqual(e["vad_threshold_db"]["value"], 10)       # noise -71.2 is between -75 and -60
        self.assertEqual(e["preroll_bytes"]["value"], 12288)       # 3 s of 4000 B/s, below the RAM cap of 20480
        self.assertEqual(e["stall_buffer_ms"]["value"], 200)
        self.assertEqual(e["xfer_chunk_bytes"]["value"], 230)
        self.assertEqual(e["adv_normal_ms"]["value"], 1000)
        self.assertEqual(e["clock_drift_ppm_correction"]["value"], -18)
        self.assertEqual(e["stack_headroom_bytes"]["value"], 1616)
        self.assertEqual(e["stall_buffer_bytes"]["value"], 1024)
        self.assertEqual(e["mic_gain_db"]["confidence"], "low")
        self.assertTrue(any("stack headroom" in w for w in prof["warnings"]))

    def test_small_board_confidence(self):
        prof = profile.build_profile(board(fleet(), B))
        self.assertEqual(prof["testers"], 3)
        # confidence follows the testers actually used, so an excluded outlier lowers it
        for e in prof["entries"]:
            used = int(re.match(r"median of (\d+) tester", e["basis"]).group(1)) if e["basis"].startswith("median") else 3
            self.assertEqual(e["confidence"], "medium" if used in (3, 4) else "low", e["key"])
    def test_sim_refused_without_flag(self):
        sim = [bench_bundle(A, "t1", sim=True)]
        with self.assertRaises(profile.ProfileError):
            profile.build_profile(sim)
        self.assertTrue(profile.build_profile(sim, allow_sim=True)["entries"])

    def test_stub_encoder_is_left_out_of_opus_numbers(self):
        base = board(fleet(), A)

        def wild(recs):
            set_metric(recs, "opus.bytes_per_s", 90000)
            set_metric(recs, "opus.cpu_pct", 900)
        stub = bench_bundle(A, "t1", seed=50, mutate=wild, encoder="stub")
        before = self.entries(profile.build_profile(base))
        after_prof = profile.build_profile(base + [stub])
        after = self.entries(after_prof)
        self.assertEqual(before["preroll_bytes"]["value"], after["preroll_bytes"]["value"])
        self.assertEqual(before["opus_cpu_pct_median"]["value"], after["opus_cpu_pct_median"]["value"])
        self.assertTrue(any("stub" in n for n in after_prof["excluded"]))

    def test_only_stub_bundles_gives_no_opus_entries(self):
        prof = profile.build_profile([bench_bundle(A, "t1", encoder="stub")])
        keys = self.entries(prof)
        self.assertNotIn("preroll_bytes", keys)
        self.assertNotIn("opus_cpu_pct_median", keys)
        self.assertIn("mic_gain_db", keys)

    def test_two_boards_refused(self):
        with self.assertRaises(profile.ProfileError):
            profile.build_profile(fleet())

    def test_conf_output_marks_proposed_and_wired(self):
        text = profile.format_conf(profile.build_profile(board(fleet(), A)))
        self.assertRegex(text, r"(?m)^CONFIG_MF_PREROLL_BYTES=\d+$")
        self.assertRegex(text, r"(?m)^# CONFIG_MF_MIC_GAIN_DB=-?\d+ +\(proposed, not wired yet\)$")
        self.assertNotRegex(text, r"(?m)^CONFIG_MF_MIC_GAIN_DB")

    def test_warnings(self):
        def loud(recs):
            set_metric(recs, "mic.tone_peak", 32500)
            set_metric(recs, "opus.cpu_pct", 75)
        prof = profile.build_profile([bench_bundle(A, "t1", mutate=loud)])
        text = " ".join(prof["warnings"])
        self.assertIn("clipping", text)
        self.assertIn("75", text)


def write_capture(path, start_s, phases_ma, currents_ma, header, unit_ua=True, step_s=0.1, seed=7):
    """A capture whose first phase begins start_s seconds in."""
    rng = random.Random(seed)
    total = start_s + sum(d for d, _ in phases_ma) + 20
    rows = [header]
    n = int(total / step_s)
    for i in range(n):
        t = i * step_s
        ma = currents_ma(t)
        ma *= 1 + rng.uniform(-0.02, 0.02)
        rows.append(["%.1f" % (t * 1000) if unit_ua else "%.1f" % t, "%.3f" % (ma * 1000 if unit_ua else ma)])
    with open(path, "w", newline="") as fh:
        for r in rows:
            fh.write(",".join(r) + "\n")


class Ppk2Tests(unittest.TestCase):
    MA = [1, 5, 8, 3, 2, 0.5, 0.3, 6, 4, 7]

    def setUp(self):
        self.recs = synth.builtin_base(A)
        self.bundle_text = "\n".join(bundle_of(self.recs, "t1").lines) + "\n"
        durations = [p["ms"] / 1000.0 for p in self.recs if p["k"] == "phase"]
        self.phases = list(zip(durations, self.MA))
        self.start = 37.0

        def current(t):
            x = t - self.start
            if x < 0:
                return 0.1
            for d, ma in self.phases:
                if x < d:
                    return ma
                x -= d
            return 0.1
        self.current = current

    def check_filled(self, text):
        self.assertEqual(verify_bundle(text), [])
        b = parse_bundle(text)
        self.assertEqual(check(b.all_records), [])
        got = [r["ma"] for r in b.records if r["k"] == "phase"]
        for g, want in zip(got, self.MA):
            self.assertIsNotNone(g)
            self.assertAlmostEqual(g, want, delta=want * 0.03)

    def test_auto_align_recovers_a_known_offset(self):
        with scratch() as tmp:
            path = tmp + "/cap.csv"
            write_capture(path, self.start, self.phases, self.current, ["Timestamp(ms)", "Current(uA)"])
            text, info = ppk2.apply_capture(self.bundle_text, path, auto=True)
        self.assertEqual(info["offset_s"], 37)
        self.assertGreater(info["improvement"], 0.5)
        self.check_filled(text)

    def test_explicit_offset(self):
        with scratch() as tmp:
            path = tmp + "/cap.csv"
            write_capture(path, self.start, self.phases, self.current, ["Timestamp(ms)", "Current(uA)"])
            text, info = ppk2.apply_capture(self.bundle_text, path, offset_s=37)
        self.check_filled(text)
        self.assertEqual(info["phases_filled"], 10)

    def test_wrong_offset_gives_wrong_numbers(self):
        with scratch() as tmp:
            path = tmp + "/cap.csv"
            write_capture(path, self.start, self.phases, self.current, ["Timestamp(ms)", "Current(uA)"])
            text, _ = ppk2.apply_capture(self.bundle_text, path, offset_s=0)
        got = [r["ma"] for r in parse_bundle(text).records if r["k"] == "phase"]
        self.assertNotAlmostEqual(got[0], 1.0, delta=0.1)

    def test_flat_capture_is_refused_by_auto_align(self):
        with scratch() as tmp:
            path = tmp + "/cap.csv"
            write_capture(path, 0, self.phases, lambda t: 2.0, ["Timestamp(ms)", "Current(uA)"])
            with self.assertRaises(ppk2.CaptureError):
                ppk2.apply_capture(self.bundle_text, path, auto=True)

    def test_header_variants(self):
        with scratch() as tmp:
            path = tmp + "/cap.csv"
            write_capture(path, self.start, self.phases, self.current, ["Time [ms]", "Current [uA]"])
            text, _ = ppk2.apply_capture(self.bundle_text, path, offset_s=37)
        self.check_filled(text)

    def test_ina219_csv(self):
        with scratch() as tmp:
            path = tmp + "/cap.csv"
            write_capture(path, self.start, self.phases, self.current, ["time_s", "current_ma"], unit_ua=False)
            text, info = ppk2.apply_capture(self.bundle_text, path, auto=True, ina219=True)
        self.assertEqual(info["offset_s"], 37)
        self.check_filled(text)

    def test_log_bundle_is_refused(self):
        log = "\n".join(bundle_of(synth.synth_log(A, "t1", 1, 2), "t1").lines) + "\n"
        with scratch() as tmp:
            path = tmp + "/cap.csv"
            write_capture(path, 0, self.phases, self.current, ["Timestamp(ms)", "Current(uA)"])
            with self.assertRaises(ppk2.CaptureError):
                ppk2.apply_capture(log, path)


if __name__ == "__main__":
    unittest.main()

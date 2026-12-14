"""Per board report from one or more bundles, as text and as JSON."""
import csv
import statistics

from .bundle import read_text, verify_bundle
from .parser import parse_bundle

# Battery window used to turn a millivolt drop rate into hours. Low confidence by construction.
USABLE_MV = 900
MIN_PHASE_MS_FOR_RATE = 60000
MIN_DISCHARGE_POINTS = 10
TARGET_TONE_DBFS = -20
SAMPLES_PER_MS = 16              # the microphone's 16 kHz


class ReportError(Exception):
    pass


def load_bundle(path):
    text = read_text(path)
    errors = verify_bundle(text)
    if errors:
        raise ReportError("%s: %s" % (path, "; ".join(errors)))
    return parse_bundle(text)


def median(values):
    values = [v for v in values if v is not None]
    return statistics.median(values) if values else None


def bench_summary(records):
    """name -> summary dict for the metric and stat records of one bench bundle."""
    out = {}
    for r in records:
        k = r.get("k")
        if k == "metric" and isinstance(r.get("v"), (int, float)):
            out[r["name"]] = {"kind": "metric", "unit": r.get("u"), "v": r["v"]}
        elif k == "stat":
            out[r["name"]] = {"kind": "stat", "unit": r.get("u"), "n": r.get("n"),
                              "min": r.get("min"), "med": r.get("med"), "p95": r.get("p95"),
                              "max": r.get("max"), "mean": r.get("mean")}
    return out


def scalar(summary, name, field=None):
    """One number for a metric: v for a metric, med (or the given field) for a stat."""
    s = summary.get(name)
    if s is None:
        return None
    if s["kind"] == "metric":
        return s["v"]
    return s.get(field or "med")


def read_labels(path):
    labels = []
    with open(path, "r", encoding="utf-8", newline="") as fh:
        for row in csv.DictReader(fh):
            labels.append((int(row["boot"]), float(row["from_s"]), float(row["to_s"])))
    return labels


def _aggregate_metrics(bench):
    names = []
    for b in bench:
        for n in b["summary"]:
            if n not in names:
                names.append(n)
    out = {}
    for n in names:
        rows = [b["summary"][n] for b in bench if n in b["summary"]]
        if rows[0]["kind"] == "metric":
            vals = [r["v"] for r in rows]
            out[n] = {"kind": "metric", "unit": rows[0]["unit"], "value": median(vals),
                      "min": min(vals), "max": max(vals), "runs": len(vals)}
        else:
            out[n] = {"kind": "stat", "unit": rows[0]["unit"], "median": median([r["med"] for r in rows]),
                      "p95": median([r["p95"] for r in rows]), "max": max(r["max"] for r in rows),
                      "runs": len(rows)}
    return out


def _aggregate_phases(bench):
    names = []
    for b in bench:
        for p in b["phases"]:
            if p["name"] not in names:
                names.append(p["name"])
    out = []
    for n in names:
        rows = [p for b in bench for p in b["phases"] if p["name"] == n]
        ms = median([r.get("ms") for r in rows])
        mv = median([r["mv0"] - r["mv1"] for r in rows if r.get("mv0") is not None and r.get("mv1") is not None])
        pct = median([r["pct0"] - r["pct1"] for r in rows if r.get("pct0") is not None and r.get("pct1") is not None])
        ma = median([r.get("ma") for r in rows])
        entry = {"name": n, "ms": ms, "mv_drop": mv, "pct_drop": pct, "ma": ma,
                 "hours_per_100mah": None, "est_hours_from_mv": None, "est_confidence": None}
        if ma:
            entry["hours_per_100mah"] = round(100.0 / ma, 2)
            entry["est_confidence"] = "medium"
        if mv and mv > 0 and ms and ms >= MIN_PHASE_MS_FOR_RATE:
            rate = mv / (ms / 3600000.0)
            entry["est_hours_from_mv"] = round(USABLE_MV / rate, 1)
            if entry["est_confidence"] is None:
                entry["est_confidence"] = "low"
        out.append(entry)
    return out


def analyze_bench(bundles):
    bench = []
    for b in bundles:
        if b.kind != "bench":
            continue
        bench.append({"summary": bench_summary(b.records),
                      "phases": [r for r in b.records if r.get("k") == "phase"],
                      "skips": [r for r in b.records if r.get("k") == "skip"],
                      "notes": [r for r in b.records if r.get("k") == "note"]})
    if not bench:
        return None
    metrics = _aggregate_metrics(bench)

    def mv(name, field="value"):
        m = metrics.get(name)
        return None if m is None else m.get(field)

    tone = mv("mic.tone_dbfs")
    derived = {
        "mic_snr_db": mv("mic.snr_db"),
        "mic_gain_to_target_db": None if tone is None else round(TARGET_TONE_DBFS - tone, 1),
        "mic_lost_samples": mv("mic.lost_samples", "max"),
        "mic_gap_events": mv("mic.gap_events", "max"),
        "mic_longest_gap_samples": mv("mic.longest_gap_samples", "max"),
        "mic_longest_gap_ms": None if mv("mic.longest_gap_samples", "max") is None else round(mv("mic.longest_gap_samples", "max") / SAMPLES_PER_MS, 3),
        "opus_cpu_pct": mv("opus.cpu_pct"),
        "opus_encode_us_p95": mv("opus.encode_us", "p95"),
        "card_worst_stall_ms": mv("card.worst_stall_ms"),
        "ble_connect_ms": mv("ble.connect_ms"),
        "ble_throughput_kbps": mv("ble.throughput_kbps"),
        "clock_drift_ppm": mv("clock.drift_ppm"),
        "ram_headroom_kb": None, "stack_headroom_bytes": None,
    }
    if mv("mem.ram_total_kb") is not None and mv("mem.ram_static_kb") is not None:
        derived["ram_headroom_kb"] = mv("mem.ram_total_kb") - mv("mem.ram_static_kb")
    if mv("mem.stack_size_b") is not None and mv("mem.stack_used_b") is not None:
        derived["stack_headroom_bytes"] = mv("mem.stack_size_b") - mv("mem.stack_used_b")
    skips = {}
    for b in bench:
        for s in b["skips"]:
            skips.setdefault(s["name"], [])
            if s["why"] not in skips[s["name"]]:
                skips[s["name"]].append(s["why"])
    notes = []
    for b in bench:
        for n in b["notes"]:
            if n["text"] not in notes:
                notes.append(n["text"])
    return {"runs": len(bench), "metrics": metrics, "phases": _aggregate_phases(bench),
            "derived": derived, "skips": skips, "notes": notes}


def analyze_log(bundles, labels=None):
    logs = [(i, b) for i, b in enumerate(bundles) if b.kind == "log"]
    if not logs:
        return None
    mins, boots, conns, xfers = [], [], [], []
    for i, b in logs:
        for r in b.records:
            k = r.get("k")
            if k == "min":
                mins.append((i, r))
            elif k == "boot":
                boots.append(r)
            elif k == "conn":
                conns.append(r)
            elif k == "xfer":
                xfers.append(r)
    n = len(mins)
    hours = n / 60.0
    out = {"runs": len(logs), "minutes": n, "hours": round(hours, 2)}
    # Battery slope over discharging minutes, pooled across boots.
    groups = {}
    for i, r in mins:
        if r.get("chg") == 0 and r.get("pct") is not None:
            groups.setdefault((i, r["b"]), []).append((r["t"] / 3600.0, r["pct"]))
    sxy = sxx = 0.0
    points = 0
    for pts in groups.values():
        if len(pts) < 2:
            continue
        mx = sum(p[0] for p in pts) / len(pts)
        my = sum(p[1] for p in pts) / len(pts)
        sxy += sum((p[0] - mx) * (p[1] - my) for p in pts)
        sxx += sum((p[0] - mx) ** 2 for p in pts)
        points += len(pts)
    slope = sxy / sxx if sxx > 0 and points >= MIN_DISCHARGE_POINTS else None
    out["battery_pct_per_h"] = None if slope is None else round(-slope, 3)
    out["battery_hours"] = round(100.0 / -slope, 1) if slope is not None and slope < 0 else None
    out["discharging_minutes"] = sum(len(p) for p in groups.values())
    trig = sum(r.get("trig", 0) for _, r in mins)
    out["triggers"] = trig
    out["triggers_per_h"] = round(trig / hours, 3) if hours else None
    out["trigger_minute_share"] = round(sum(1 for _, r in mins if r.get("trig", 0) > 0) / n, 4) if n else None
    for key in ("rej_band", "rej_short"):
        total = sum(r.get(key, 0) for _, r in mins)
        out[key + "_total"] = total
        out[key + "_per_h"] = round(total / hours, 3) if hours else None
    reasons = {}
    for r in boots:
        reasons[r["reset"]] = reasons.get(r["reset"], 0) + 1
    out["boots"] = len(boots)
    out["resets"] = reasons
    out["abnormal_resets"] = sum(c for k, c in reasons.items() if k in ("watchdog", "brownout", "other"))
    ups = [c for c in conns if c.get("ev") == "up"]
    downs = [c for c in conns if c.get("ev") == "down"]
    out["connections"] = len(ups)
    out["connection_median_s"] = median([c.get("dur_s") for c in downs])
    tb = sum(x["bytes"] for x in xfers)
    tms = sum(x["ms"] for x in xfers)
    out["xfers"] = len(xfers)
    out["xfer_bytes"] = tb
    out["xfer_kBps"] = round(tb / tms, 3) if tms else None
    out["xfer_retries"] = sum(x["retries"] for x in xfers)
    out["xfer_retries_per_mb"] = round(out["xfer_retries"] / (tb / 1e6), 3) if tb else None
    out["false_trigger_per_h"] = None
    out["miss_rate"] = None
    out["labels"] = "needs labels"
    if labels is not None:
        speech_min = 0
        missed = 0
        false_trig = 0
        for _, r in mins:
            t = r["t"]
            speech = any(b == r["b"] and lo < t and hi > t - 60 for b, lo, hi in labels)
            if speech:
                speech_min += 1
                if r.get("trig", 0) == 0:
                    missed += 1
            else:
                false_trig += r.get("trig", 0)
        out["labels"] = "ok"
        out["speech_minutes"] = speech_min
        out["false_trigger_per_h"] = round(false_trig / hours, 3) if hours else None
        out["miss_rate"] = round(missed / speech_min, 4) if speech_min else None
    return out


def report(bundles, labels=None):
    if not bundles:
        raise ReportError("no bundles given")
    boards = {b.board for b in bundles}
    if len(boards) != 1:
        raise ReportError("a report is for one board, got: %s" % ", ".join(sorted(str(x) for x in boards)))
    src = bundles[0].source
    return {
        "board": src.get("board"), "mcu": src.get("mcu"),
        "firmware": sorted({str(b.source.get("fw")) for b in bundles}),
        "encoder": sorted({str(b.source.get("encoder")) for b in bundles}),
        "sim": any(b.source.get("sim") for b in bundles),
        "testers": len({b.tester for b in bundles}),
        "bundles": len(bundles),
        "bench": analyze_bench(bundles),
        "log": analyze_log(bundles, labels),
    }


def _n(v, digits=1):
    if v is None:
        return "n/a"
    if isinstance(v, float):
        text = ("%." + str(digits) + "f") % v
        return text.rstrip("0").rstrip(".") if "." in text else text
    return str(v)


def format_text(rep):
    out = []
    out.append("Board %s (%s), %d bundle(s) from %d tester(s)%s" % (
        rep["board"], rep["mcu"], rep["bundles"], rep["testers"], ", SIMULATED numbers" if rep["sim"] else ""))
    out.append("Firmware %s, encoder %s" % (", ".join(rep["firmware"]), ", ".join(rep["encoder"])))
    b = rep["bench"]
    if b:
        out.append("")
        out.append("BENCH (%d run(s))" % b["runs"])
        d = b["derived"]
        out.append("Microphone: noise %s dBFS (p95 %s), SNR %s dB, tone %s dBFS, gain to reach %d dBFS: %s dB" % (
            _n(_v(b, "mic.noise_dbfs")), _n(_v(b, "mic.noise_p95_dbfs")), _n(d["mic_snr_db"]),
            _n(_v(b, "mic.tone_dbfs")), TARGET_TONE_DBFS, _n(d["mic_gain_to_target_db"])))
        out.append(_gap_line(d))
        out.append("Opus: encode median %s us, p95 %s us, CPU %s %%, %s B/s" % (
            _n(_m(b, "opus.encode_us", "median")), _n(d["opus_encode_us_p95"]), _n(d["opus_cpu_pct"]),
            _n(_v(b, "opus.bytes_per_s"))))
        out.append("Card: %s MB, worst stall %s ms, write %s kB/s" % (
            _n(_v(b, "card.size_mb")), _n(d["card_worst_stall_ms"]), _n(_v(b, "card.write_kbps"))))
        out.append("BLE: connect %s ms, mtu %s, interval %s ms, throughput %s kbit/s, retries %s" % (
            _n(d["ble_connect_ms"]), _n(_v(b, "ble.mtu")), _n(_v(b, "ble.interval_ms")),
            _n(d["ble_throughput_kbps"]), _n(_v(b, "ble.retries"))))
        out.append("Clock drift: %s ppm. RAM headroom: %s kB. Stack headroom: %s B" % (
            _n(d["clock_drift_ppm"]), _n(d["ram_headroom_kb"]), _n(d["stack_headroom_bytes"])))
        out.append("")
        out.append("All metrics")
        for name, m in b["metrics"].items():
            if m["kind"] == "metric":
                out.append("  %-24s %s %s" % (name, _n(m["value"], 3), m["unit"]))
            else:
                out.append("  %-24s med %s, p95 %s, max %s %s" % (
                    name, _n(m["median"], 3), _n(m["p95"], 3), _n(m["max"], 3), m["unit"]))
        out.append("")
        out.append("Phases (battery drop, mean current, life estimate)")
        for p in b["phases"]:
            life = ""
            if p["hours_per_100mah"] is not None:
                life = ", %s h per 100 mAh (capacity unknown)" % _n(p["hours_per_100mah"], 2)
            elif p["est_hours_from_mv"] is not None:
                life = ", about %s h from the mV drop rate (low confidence)" % _n(p["est_hours_from_mv"])
            out.append("  %-6s %s s, drop %s mV / %s %%, current %s mA%s" % (
                p["name"], _n((p["ms"] or 0) / 1000.0), _n(p["mv_drop"]), _n(p["pct_drop"]), _n(p["ma"], 3), life))
        if b["skips"]:
            out.append("")
            out.append("Skipped")
            for name, why in b["skips"].items():
                out.append("  %s: %s" % (name, "; ".join(why)))
        for note in b["notes"]:
            out.append("Note: " + note)
    lg = rep["log"]
    if lg:
        out.append("")
        out.append("LOG (%d run(s), %s h, %d minutes)" % (lg["runs"], _n(lg["hours"], 2), lg["minutes"]))
        out.append("Battery: %s h from the discharge slope (%s %%/h over %d discharging minutes)" % (
            _n(lg["battery_hours"]), _n(lg["battery_pct_per_h"], 3), lg["discharging_minutes"]))
        out.append("Triggers: %d, %s per hour, %s of minutes have one" % (
            lg["triggers"], _n(lg["triggers_per_h"], 2), _n(lg["trigger_minute_share"], 3)))
        out.append("Rejections per hour: band %s, short %s" % (_n(lg["rej_band_per_h"], 2), _n(lg["rej_short_per_h"], 2)))
        out.append("Boots %d, resets %s, abnormal %d" % (
            lg["boots"], ", ".join("%s %d" % kv for kv in sorted(lg["resets"].items())) or "none", lg["abnormal_resets"]))
        out.append("Connections %d, median link %s s" % (lg["connections"], _n(lg["connection_median_s"])))
        out.append("Upload: %d transfers, %s kB/s, retries %d (%s per MB)" % (
            lg["xfers"], _n(lg["xfer_kBps"], 2), lg["xfer_retries"], _n(lg["xfer_retries_per_mb"], 2)))
        if lg["labels"] == "ok":
            out.append("False triggers per hour: %s. Miss rate: %s (%d speech minutes)" % (
                _n(lg["false_trigger_per_h"], 2), _n(lg["miss_rate"], 3), lg["speech_minutes"]))
        else:
            out.append("False trigger and miss rates: needs labels (pass --labels labels.csv)")
    return "\n".join(out) + "\n"


def _gap_line(d):
    """The audio path's lost samples in one line (with several runs, the worst of each)."""
    lost = d["mic_lost_samples"]
    if lost is None:
        return "Audio path: lost samples not measured (see Skipped)"
    return "Audio path: %s samples lost (%s ms) in %s gap(s), longest %s samples (%s ms)%s" % (
        _n(lost), _n(lost / SAMPLES_PER_MS, 3), _n(d["mic_gap_events"]), _n(d["mic_longest_gap_samples"]),
        _n(d["mic_longest_gap_ms"], 3), "" if lost == 0 else ", the recorder would have holes in its audio")


def _v(b, name):
    m = b["metrics"].get(name)
    return None if m is None else m.get("value")


def _m(b, name, field):
    m = b["metrics"].get(name)
    return None if m is None else m.get(field)

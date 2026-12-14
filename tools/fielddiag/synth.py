"""Synthetic dumps and bundles for tests and demos. They are marked with a `note` record."""
import copy
import hashlib
import random
from pathlib import Path

import mfbrand

from .bundle import make_bundle
from .gen_schema import read_tsv
from .parser import crc32_hex, dumps, lines_bytes, parse_dump

FIXTURE = Path(__file__).resolve().parents[2] / "tests" / "fixtures" / "fielddiag" / "bench_sim.txt"
CREATED = "2026-11-23"
SYNTH_NOTE = "synthetic data made by fielddiag synth, not a measurement"

MCUS = {"xiao": "nrf52840", "dk2": "nrf5340", "esp": "esp32s3"}

PHASES = [("quiet", 60000), ("tone", 30000), ("opus", 60000), ("card", 120000), ("wake", 60000),
          ("idle", 120000), ("adv", 120000), ("rec", 120000), ("conn", 60000), ("ble", 60000)]

METRIC_BASE = {
    "boot.ms": 820, "boot.mic_ms": 140, "mic.noise_dbfs": -71.2, "mic.noise_p95_dbfs": -66.8,
    "mic.dc_lsb": 12, "mic.tone_dbfs": -21.5, "mic.tone_peak": 9800, "mic.snr_db": 49.7,
    "mic.clipped_frames": 0, "mic.lost_samples": 0, "mic.gap_events": 0, "mic.longest_gap_samples": 0, "opus.cpu_pct": 38.5, "opus.bytes_per_s": 4000, "card.size_mb": 29820,
    "card.init_ms": 410, "card.write_kbps": 1850, "card.worst_stall_ms": 96, "ble.connect_ms": 4200,
    "ble.mtu": 247, "ble.interval_ms": 30, "ble.throughput_kbps": 410, "ble.retries": 12,
    "clock.drift_ppm": 18, "clock.span_s": 600, "mem.ram_static_kb": 96, "mem.ram_total_kb": 256,
    "mem.stack_used_b": 2480, "mem.stack_size_b": 4096,
}
STAT_BASE = {
    "opus.encode_us": (500, 2900, 3100, 3300, 4100, 3120.5),
    "card.write_us": (400, 180, 450, 2100, 9000, 610.0),
    "card.sync_ms": (40, 3, 8, 21, 40, 10.0),
    "wake.latency_us": (200, 40, 62, 95, 140, 66.0),
}
STEADY = ("mem.", "card.size_mb")
ADDITIVE = {"dBFS": 0.8, "dB": 0.8, "ppm": 4.0, "lsb": 3.0}
BOARD_SHIFT = {"dBFS": 3.0, "dB": 3.0, "ppm": 10.0, "lsb": 5.0}


def tester_id(name):
    """A 32 hex id from a label (a 32 hex label is used as it is)."""
    name = name.strip().lower()
    if len(name) == 32 and all(c in "0123456789abcdef" for c in name):
        return name
    return hashlib.md5(name.encode("utf-8")).hexdigest()


def mcu_for(board):
    for key, mcu in MCUS.items():
        if key in board:
            return mcu
    return "nrf52840"


def render_dump(records):
    lines = [dumps(r) for r in records]
    return ("MFDIAG-BEGIN 1\n" + "".join(l + "\n" for l in lines) +
            "MFDIAG-END crc=%s lines=%d\n" % (crc32_hex(lines_bytes(lines)), len(lines)))


def _caps(board):
    return {"battery_sensing": True, "board": board, "buttons": 1, "fw_version": "0.1.0",
            "mic": {"hw_wake": False, "kind": "pdm"}, "model": "Omi DK2", "motion": False,
            "priority_classes": 3, "protocol": 1, "ptt": {"gestures": ["tap_tap", "hold"], "haptic": True, "max_s": 60},
            "ram_tier": "medium", "storage": {"bytes": 31268536320, "card_detect": True, "hours": 540,
                                              "kind": "sd_card", "removable": True}, "wifi": False}


def builtin_base(board="xiao_sense"):
    table = {m["name"]: m for m in read_tsv()}
    recs = [{"k": "hdr", "fmt": 1, "mode": "bench", "fw": mfbrand.load()["slug"] + "-bench-0.1.0", "model": "Omi DK2",
             "board": board, "mcu": mcu_for(board), "encoder": "opus", "sim": False, "clips": False,
             "scale": 100, "reset": "power", "caps": _caps(board)}]
    mv, pct = 4150, 90
    for name, ms in PHASES:
        drop = max(1, ms // 20000)
        recs.append({"k": "phase", "name": name, "ms": ms, "mv0": mv, "mv1": mv - drop,
                     "pct0": pct, "pct1": pct, "ma": None})
        mv -= drop
    for name, row in table.items():
        if row["kind"] == "metric":
            rec = {"k": "metric", "name": name, "u": row["unit"], "v": METRIC_BASE[name]}
            if name == "mic.noise_dbfs":
                rec["n"] = 750
            recs.append(rec)
        else:
            n, lo, med, p95, hi, mean = STAT_BASE[name]
            recs.append({"k": "stat", "name": name, "u": row["unit"], "n": n, "min": lo, "med": med,
                         "p95": p95, "max": hi, "mean": mean})
    total = sum(ms for _, ms in PHASES) + 10000
    recs.append({"k": "done", "ms": total, "phases": len(PHASES), "skipped": 0})
    return recs


def _base_records(base, board):
    if base is None:
        if FIXTURE.exists():
            base = FIXTURE.read_text(encoding="utf-8")
        else:
            return builtin_base(board)
    if isinstance(base, str):
        d = parse_dump(base)
        if not d.ok:
            raise ValueError("the base dump is not valid: " + "; ".join(d.errors))
        return copy.deepcopy(d.records)
    return copy.deepcopy(list(base))


def _clamp(v, row):
    return max(row["min"], min(row["max"], v))


def _shape(v, was_int, row):
    v = _clamp(v, row)
    return int(round(v)) if was_int else round(v, 3)


def synth_bench(board, tester, seed, base=None):
    """Return the records of a synthetic bench dump (hdr first, done last)."""
    table = {m["name"]: m for m in read_tsv()}
    recs = _base_records(base, board)
    shift = random.Random("board:" + board)
    rng = random.Random("tester:%s:%s:%s" % (board, tester, seed))
    out = []
    for r in recs:
        r = dict(r)
        k = r.get("k")
        row = table.get(r.get("name"))
        if k == "hdr":
            r["board"] = board
            r["mcu"] = mcu_for(board)
            r["sim"] = False
            r["clips"] = False
            r["scale"] = 100
            if isinstance(r.get("caps"), dict):
                r["caps"] = dict(r["caps"], board=board)
        elif k in ("metric", "stat") and row:
            unit = row["unit"]
            steady = r["name"].startswith(STEADY)
            if unit in ADDITIVE:
                delta = shift.uniform(-BOARD_SHIFT[unit], BOARD_SHIFT[unit]) + rng.gauss(0, ADDITIVE[unit])
                fn = lambda x, d=delta: x + d
            else:
                factor = shift.uniform(0.92, 1.08) * (1.0 if steady else 1.0 + rng.gauss(0, 0.03))
                fn = lambda x, f=factor: x * f
            fields = ["v"] if k == "metric" else ["min", "med", "p95", "max", "mean"]
            for f in fields:
                if isinstance(r.get(f), (int, float)):
                    r[f] = _shape(fn(r[f]), isinstance(r[f], int) and unit not in ("dBFS", "dB"), row)
            if k == "stat":
                ordered = sorted(r[f] for f in ("min", "med", "p95", "max"))
                r["min"], r["med"], r["p95"], r["max"] = ordered
                r["mean"] = max(r["min"], min(r["max"], r["mean"]))
        elif k == "phase":
            for f in ("mv0", "mv1"):
                if isinstance(r.get(f), int):
                    r[f] += int(round(rng.gauss(0, 3)))
            if isinstance(r.get("mv0"), int) and isinstance(r.get("mv1"), int) and r["mv1"] > r["mv0"]:
                r["mv1"] = r["mv0"]
        out.append(r)
    if not any(r.get("k") == "note" and "synthetic" in r.get("text", "") for r in out):
        done_at = next((i for i, r in enumerate(out) if r.get("k") == "done"), len(out))
        out.insert(done_at, {"k": "note", "text": SYNTH_NOTE})
    return out


def synth_log(board, tester, seed, hours):
    """Return the records of a synthetic log dump with a watchdog reset in the middle."""
    rng = random.Random("log:%s:%s:%s" % (board, tester, seed))
    shift = random.Random("board:" + board)
    life_h = 60 + shift.uniform(0, 30)
    n = max(4, int(round(hours * 60)))
    mid = n // 2
    hdr = {"k": "hdr", "fmt": 1, "mode": "log", "fw": mfbrand.load()["slug"] + "-0.1.0", "model": "Omi DK2", "board": board,
           "mcu": mcu_for(board), "encoder": "opus", "sim": False, "clips": False, "scale": 100,
           "reset": "power", "caps": _caps(board)}
    recs = [hdr, {"k": "note", "text": SYNTH_NOTE}, {"k": "boot", "b": 1, "t": 0, "reset": "power"}]
    b, start = 1, 0
    for i in range(1, n + 1):
        if i == mid:
            b, start = 2, i
            recs.append({"k": "boot", "b": 2, "t": 0, "reset": "watchdog"})
        t = (i - start) * 60
        pct = max(1, int(round(100 - 100.0 * (i / 60.0) / life_h)))
        voiced = rng.randint(0, 400)
        trig = rng.randint(0, 2) if voiced > 250 else 0
        recs.append({"k": "min", "b": b, "t": t, "mv": 3300 + 9 * pct, "pct": pct, "chg": 0,
                     "floor": round(-62 + rng.gauss(0, 2), 1), "frames": 3000, "voiced": voiced,
                     "trig": trig, "hang": rng.randint(0, 900), "rej_band": rng.randint(0, 40),
                     "rej_short": rng.randint(0, 5), "stall_ms": rng.randint(0, 80), "adv": "normal"})
        if i % 90 == 0 and i + 2 <= n:
            recs.append({"k": "conn", "b": b, "t": t + 10, "ev": "up"})
            recs.append({"k": "xfer", "b": b, "t": t + 100, "bytes": 524288,
                         "ms": int(9100 * (1 + rng.gauss(0, 0.05))), "retries": rng.randint(5, 20)})
            recs.append({"k": "conn", "b": b, "t": t + 100, "ev": "down", "dur_s": 90})
    return recs


def synth_bundle(records, tester, created=CREATED):
    return make_bundle(records, tester_id(tester), created)

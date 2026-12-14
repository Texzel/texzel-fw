"""Fill the phase `ma` of a bench bundle from a PPK2 (or INA219 style) current capture."""
import csv
import statistics

from .bundle import finish_bundle, read_text, verify_bundle
from .parser import dumps, parse_bundle
from .report import ReportError

BIN_S = 0.1                 # capture is reduced to 100 ms bins
SEARCH_S = 90               # auto align searches plus and minus this many seconds
IMPROVE_MIN = 0.20          # auto align is refused below this improvement
MIN_SECONDS_PER_PHASE = 2   # a phase needs this many seconds of capture to count

TIME_UNITS = {"ms": 1e-3, "s": 1.0, "us": 1e-6, "µs": 1e-6, "μs": 1e-6}
CURRENT_UNITS = {"ua": 1e-3, "µa": 1e-3, "μa": 1e-3, "ma": 1.0, "a": 1e3, "na": 1e-6}


class CaptureError(ReportError):
    pass


def _unit_of(header_cell, table, default):
    text = header_cell.strip().lower()
    for sep in ("(", "[", "_"):
        if sep in text:
            tail = text.split(sep)[-1].strip(")] ")
            if tail in table:
                return table[tail]
    if text.endswith("_ms") or text.endswith("(ms)"):
        return table.get("ms", default)
    return default


def read_capture(path, ina219=False):
    """Return (bins, seconds) where bins maps a 100 ms bin index to [sum_mA, count]."""
    bins = {}
    with open(path, "r", encoding="utf-8-sig", newline="") as fh:
        rows = csv.reader(fh)
        first = next(rows, None)
        if first is None or len(first) < 2:
            raise CaptureError("the capture has no data")
        t_scale, i_scale = (1.0, 1.0) if ina219 else (1e-3, 1e-3)
        pending = None
        try:
            float(first[0])
            pending = first      # no header row
        except ValueError:
            names = [c.strip().lower() for c in first]
            ti = next((i for i, n in enumerate(names) if "time" in n), 0)
            ci = next((i for i, n in enumerate(names) if "current" in n or "ma" == n or n.endswith("_ma")), 1)
            t_scale = _unit_of(first[ti], TIME_UNITS, t_scale)
            i_scale = _unit_of(first[ci], CURRENT_UNITS, i_scale)
            cols = (ti, ci)
        else:
            cols = (0, 1)
        t0 = None
        for row in ([pending] if pending else []) + list(_iter(rows)):
            try:
                t = float(row[cols[0]]) * t_scale
                i = float(row[cols[1]]) * i_scale
            except (ValueError, IndexError):
                continue
            if t0 is None:
                t0 = t
            idx = int((t - t0) / BIN_S)
            cell = bins.setdefault(idx, [0.0, 0])
            cell[0] += i
            cell[1] += 1
    if not bins:
        raise CaptureError("the capture has no readable rows")
    return bins


def _iter(rows):
    for r in rows:
        yield r


def phase_windows(phases, offset_s):
    out = []
    t = offset_s
    for p in phases:
        d = p["ms"] / 1000.0
        out.append((p["name"], t, t + d))
        t += d
    return out


def _mean(bins, lo, hi):
    s = c = 0.0
    a, b = int(round(lo / BIN_S)), int(round(hi / BIN_S))
    for idx in range(max(a, 0), b):
        cell = bins.get(idx)
        if cell:
            s += cell[0]
            c += cell[1]
    return (s / c, c) if c else (None, 0)


def window_means(bins, phases, offset_s):
    return [(name, _mean(bins, lo, hi)[0]) for name, lo, hi in phase_windows(phases, offset_s)]


def _seconds(bins, lo, hi):
    """1 Hz mean currents inside a window, skipping empty seconds."""
    out = []
    t = lo
    while t + 1 <= hi + 1e-9:
        m, _ = _mean(bins, t, t + 1)
        if m is not None and t >= 0:
            out.append(m)
        t += 1
    return out


def _cost(bins, phases, offset):
    total = 0.0
    for _, lo, hi in phase_windows(phases, offset):
        xs = _seconds(bins, lo, hi)
        if len(xs) < MIN_SECONDS_PER_PHASE:
            return None
        total += statistics.pvariance(xs)
    return total


def auto_align(bins, phases):
    """Return {offset_s, improvement, cost, reference}. Raises CaptureError when not convincing."""
    costs = {}
    for off in range(-SEARCH_S, SEARCH_S + 1):
        c = _cost(bins, phases, float(off))
        if c is not None:
            costs[off] = c
    if not costs:
        raise CaptureError("the capture is too short for the phase durations")
    best = min(costs, key=lambda o: (costs[o], abs(o)))
    reference = statistics.median(costs.values())
    improvement = 1.0 - costs[best] / reference if reference > 0 else 0.0
    if improvement < IMPROVE_MIN:
        raise CaptureError("auto align is not convincing (improvement %.0f percent, needs %.0f); give --offset"
                           % (improvement * 100, IMPROVE_MIN * 100))
    return {"offset_s": best, "improvement": round(improvement, 3), "cost": costs[best], "reference": reference}


def apply_capture(bundle_text, capture_path, offset_s=0.0, auto=False, ina219=False):
    """Return (new bundle text, info dict)."""
    errors = verify_bundle(bundle_text)
    if errors:
        raise CaptureError("the bundle is damaged: " + "; ".join(errors))
    b = parse_bundle(bundle_text)
    if b.kind != "bench":
        raise CaptureError("only bench bundles have phases")
    phases = [r for r in b.records if r.get("k") == "phase"]
    if not phases:
        raise CaptureError("the bundle has no phase records")
    bins = read_capture(capture_path, ina219)
    info = {"offset_s": float(offset_s)}
    if auto:
        info.update(auto_align(bins, phases))
        offset_s = info["offset_s"]
    means = window_means(bins, phases, float(offset_s))
    filled = 0
    it = iter(means)
    new_records = []
    for r in b.records:
        if r.get("k") == "phase":
            _, m = next(it)
            if m is not None:
                r = dict(r)
                r["ma"] = round(m, 3)
                filled += 1
        new_records.append(r)
    info["phases_filled"] = filled
    lines = [dumps(b.manifest)] + [dumps(r) for r in new_records]
    return finish_bundle(lines), info


def apply_capture_file(bundle_path, capture_path, out_path, **kw):
    text, info = apply_capture(read_text(bundle_path), capture_path, **kw)
    with open(out_path, "w", encoding="utf-8", newline="\n") as fh:
        fh.write(text)
    return info

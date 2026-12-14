"""Bundles of one board to a suggested board profile (JSON or CONFIG lines)."""
import math
import statistics

from .compare import find_outliers
from .report import SAMPLES_PER_MS, ReportError, bench_summary, scalar

# Thresholds and constants. Each one is a decision, change it here.
TARGET_TONE_DBFS = -20           # level the reference tone should land at
MIC_GAIN_LIMIT_DB = 24           # gain is clamped to plus or minus this
TONE_PEAK_CLIP = 32000           # a median tone peak above this means the input clips
VAD_DEFAULT_DB = 9               # detector threshold above the noise floor
VAD_QUIET_DBFS = -75             # noise at or below this keeps the default
VAD_NORMAL_DBFS = -60            # noise at or below this adds one dB
VAD_NOISY_DB = 12                # threshold for anything noisier
VAD_LOW_SNR_DB = 25              # below this SNR add the extra dB
VAD_LOW_SNR_EXTRA_DB = 2
VAD_CAP_DB = 18                  # the threshold never goes above this
PREROLL_SECONDS = 3              # audio kept before the trigger
PREROLL_ROUND = 1024             # bytes
PREROLL_RAM_DIVISOR = 8          # at most 1/8 of the free RAM
STALL_FACTOR = 1.5               # buffer covers 1.5 times the worst stall seen
STALL_ROUND_MS = 20
STALL_MIN_MS = 200
FRAME_OVERHEAD_BYTES = 14        # transfer frame overhead
ATT_OVERHEAD_BYTES = 3           # ATT header inside the MTU
CHUNK_MIN, CHUNK_MAX = 16, 512
ADV_DEFAULT_MS = 1000
ADV_SLOW_CONNECT_MS = 8000       # a slower connect than this shortens the advertising interval
ADV_SLOW_MS = 500
ADV_FAST_CONNECT_MS = 3000       # a faster connect than this allows a longer interval
ADV_FAST_MS = 1500
OPUS_CPU_WARN_PCT = 60
STACK_WARN_BYTES = 2048
CONF_HIGH_TESTERS = 5            # confidence high from this many testers
CONF_MEDIUM_TESTERS = 3          # medium from this many

# kconfig name, and whether the firmware reads it today
TARGETS = {
    "mic_gain_db": ("CONFIG_MF_MIC_GAIN_DB", False),
    "vad_threshold_db": ("CONFIG_MF_VAD_THRESHOLD_DB", False),
    "preroll_bytes": ("CONFIG_MF_PREROLL_BYTES", True),
    "stall_buffer_ms": ("CONFIG_MF_STALL_BUFFER_MS", False),
    "xfer_chunk_bytes": ("CONFIG_MF_XFER_CHUNK", False),
    "adv_normal_ms": ("CONFIG_MF_ADV_NORMAL_MS", False),
    "clock_drift_ppm_correction": ("CONFIG_MF_CLOCK_DRIFT_PPM", False),
}


class ProfileError(ReportError):
    pass


def _round(x):
    return int(math.floor(x + 0.5))


def _ceil_to(x, step):
    return int(math.ceil(x / step) * step)


def _confidence(n):
    if n >= CONF_HIGH_TESTERS:
        return "high"
    if n >= CONF_MEDIUM_TESTERS:
        return "medium"
    return "low"


class Profiler:
    def __init__(self, bundles, allow_sim=False):
        if not bundles:
            raise ProfileError("no bundles given")
        self.excluded = []
        self.bundles = []
        for b in bundles:
            if b.kind != "bench":
                self.excluded.append("a log bundle was ignored (profiles come from bench runs)")
                continue
            self.bundles.append(b)
        if not self.bundles:
            raise ProfileError("no bench bundles given")
        boards = {b.board for b in self.bundles}
        if len(boards) != 1:
            raise ProfileError("a profile is for one board, got: %s" % ", ".join(sorted(str(x) for x in boards)))
        self.board = self.bundles[0].board
        self.mcu = self.bundles[0].source.get("mcu")
        if any(b.source.get("sim") for b in self.bundles) and not allow_sim:
            raise ProfileError("simulator bundles are models, not measurements; pass --allow-sim to use them")
        self.summaries = [(b, bench_summary(b.records)) for b in self.bundles]
        if any(b.source.get("encoder") == "stub" for b in self.bundles):
            self.excluded.append("bundles with the stub encoder are left out of the Opus based numbers")
        self.warnings = []

    def per_tester(self, name, field=None):
        per = {}
        for b, s in self.summaries:
            if name.startswith("opus.") and b.source.get("encoder") == "stub":
                continue
            v = scalar(s, name, field)
            if v is not None:
                per.setdefault(b.tester, []).append(v)
        return {t: statistics.median(v) for t, v in per.items()}

    def agg(self, name, field=None):
        vals = self.per_tester(name, field)
        if not vals:
            return None
        _, outl = find_outliers(vals)
        bad = {o["key"] for o in outl}
        used = [v for t, v in vals.items() if t not in bad]
        return {"name": name, "value": statistics.median(used), "used": len(used), "total": len(vals),
                "outliers": [{"metric": name, "tester": o["key"], "value": o["value"]} for o in outl]}

    def entry(self, key, value, unit, aggs, info=False):
        used = min(a["used"] for a in aggs)
        total = max(a["total"] for a in aggs)
        basis = "median of %d tester%s" % (used, "" if used == 1 else "s")
        skipped = total - used
        if skipped:
            basis += ", %d outlier%s excluded" % (skipped, "" if skipped == 1 else "s")
        target, wired = (None, False) if info else TARGETS.get(key, (None, False))
        return {"key": key, "value": value, "unit": unit, "basis": basis,
                "confidence": _confidence(used),
                "outliers": [o for a in aggs for o in a["outliers"]],
                "target": target, "wired": wired, "info": info}

    def build(self):
        entries = []
        w = self.warnings

        tone = self.agg("mic.tone_dbfs")
        if tone:
            gain = max(-MIC_GAIN_LIMIT_DB, min(MIC_GAIN_LIMIT_DB, _round(TARGET_TONE_DBFS - tone["value"])))
            entries.append(self.entry("mic_gain_db", gain, "dB", [tone]))
            peak = self.agg("mic.tone_peak")
            if peak and peak["value"] > TONE_PEAK_CLIP:
                w.append("the median tone peak is %s, the input is clipping; lower the gain at the source" % _fmt(peak["value"]))

        noise = self.agg("mic.noise_dbfs")
        if noise:
            if noise["value"] <= VAD_QUIET_DBFS:
                vad = VAD_DEFAULT_DB
            elif noise["value"] <= VAD_NORMAL_DBFS:
                vad = VAD_DEFAULT_DB + 1
            else:
                vad = VAD_NOISY_DB
            aggs = [noise]
            snr = self.agg("mic.snr_db")
            if snr:
                aggs.append(snr)
                if snr["value"] < VAD_LOW_SNR_DB:
                    vad += VAD_LOW_SNR_EXTRA_DB
            entries.append(self.entry("vad_threshold_db", min(vad, VAD_CAP_DB), "dB", aggs))

        bps = self.agg("opus.bytes_per_s")
        if bps:
            preroll = _ceil_to(PREROLL_SECONDS * bps["value"], PREROLL_ROUND)
            aggs = [bps]
            total = self.agg("mem.ram_total_kb")
            static = self.agg("mem.ram_static_kb")
            if total and static:
                headroom = total["value"] - static["value"]
                cap = int(headroom / PREROLL_RAM_DIVISOR) * 1024
                if headroom > 0 and cap > 0:
                    preroll = min(preroll, cap)
            entries.append(self.entry("preroll_bytes", int(preroll), "bytes", aggs))

        stall = self.agg("card.worst_stall_ms")
        if stall:
            ms = max(STALL_MIN_MS, _ceil_to(STALL_FACTOR * stall["value"], STALL_ROUND_MS))
            entries.append(self.entry("stall_buffer_ms", ms, "ms", [stall]))
            if bps:
                entries.append(self.entry("stall_buffer_bytes", _ceil_to(ms / 1000.0 * bps["value"], PREROLL_ROUND),
                                          "bytes", [stall, bps], info=True))

        mtu = self.agg("ble.mtu")
        if mtu:
            chunk = int(mtu["value"]) - ATT_OVERHEAD_BYTES - FRAME_OVERHEAD_BYTES
            entries.append(self.entry("xfer_chunk_bytes", max(CHUNK_MIN, min(CHUNK_MAX, chunk)), "bytes", [mtu]))

        conn = self.agg("ble.connect_ms")
        if conn:
            if conn["value"] > ADV_SLOW_CONNECT_MS:
                adv = ADV_SLOW_MS
            elif conn["value"] < ADV_FAST_CONNECT_MS:
                adv = ADV_FAST_MS
            else:
                adv = ADV_DEFAULT_MS
            entries.append(self.entry("adv_normal_ms", adv, "ms", [conn]))

        drift = self.agg("clock.drift_ppm")
        if drift:
            entries.append(self.entry("clock_drift_ppm_correction", _round(-drift["value"]), "ppm", [drift]))

        cpu = self.agg("opus.cpu_pct")
        if cpu:
            entries.append(self.entry("opus_cpu_pct_median", cpu["value"], "percent", [cpu], info=True))
            if cpu["value"] > OPUS_CPU_WARN_PCT:
                w.append("Opus uses %s percent of the CPU, above %d" % (_fmt(cpu["value"]), OPUS_CPU_WARN_PCT))
        lost = self.per_tester("mic.lost_samples")
        if lost:
            worst = max(lost.values())
            longest = max(self.per_tester("mic.longest_gap_samples").values() or [0])
            a = {"used": len(lost), "total": len(lost), "outliers": []}
            e = self.entry("mic_lost_samples_worst", worst, "samples", [a], info=True)
            e["basis"] = "worst over %d tester%s, longest gap %s samples (%s ms)" % (
                len(lost), "" if len(lost) == 1 else "s", _fmt(longest), _fmt(longest / SAMPLES_PER_MS))
            entries.append(e)
            if worst > 0:
                w.append("the audio path lost up to %s samples in a run (longest gap %s ms): the recorder would have holes in its audio" % (
                    _fmt(worst), _fmt(longest / SAMPLES_PER_MS)))
        boot = self.agg("boot.ms")
        if boot:
            entries.append(self.entry("boot_ms_median", boot["value"], "ms", [boot], info=True))
        wake = self.agg("wake.latency_us", "p95")
        if wake:
            entries.append(self.entry("wake_latency_us_p95", wake["value"], "us", [wake], info=True))

        used, size = self.per_tester("mem.stack_used_b"), self.per_tester("mem.stack_size_b")
        heads = {t: size[t] - used[t] for t in used if t in size}
        if heads:
            low = min(heads.values())
            a = {"used": len(heads), "total": len(heads), "outliers": []}
            e = self.entry("stack_headroom_bytes", low, "bytes", [a], info=True)
            e["basis"] = "minimum over %d tester%s" % (len(heads), "" if len(heads) == 1 else "s")
            entries.append(e)
            if low < STACK_WARN_BYTES:
                w.append("stack headroom is only %s bytes, below %d" % (_fmt(low), STACK_WARN_BYTES))

        testers = {b.tester for b in self.bundles}
        return {"board": self.board, "mcu": self.mcu, "bundles": len(self.bundles), "testers": len(testers),
                "entries": entries, "warnings": w, "excluded": self.excluded}


def _fmt(v):
    return str(int(v)) if float(v).is_integer() else ("%.2f" % v)


def build_profile(bundles, allow_sim=False):
    return Profiler(bundles, allow_sim).build()


def format_conf(profile):
    out = ["# Suggested profile for board %s (%s) from %d bundle(s) of %d tester(s)" % (
        profile["board"], profile["mcu"], profile["bundles"], profile["testers"])]
    for note in profile["excluded"]:
        out.append("# note: " + note)
    for w in profile["warnings"]:
        out.append("# WARNING: " + w)
    for e in profile["entries"]:
        tail = "%s, confidence %s" % (e["basis"], e["confidence"])
        for o in e["outliers"]:
            tail += "; outlier %s %s from tester %s" % (o["metric"], _fmt(o["value"]), o["tester"][:8])
        if e["info"] or not e["target"]:
            out.append("# info: %s = %s %s (%s)" % (e["key"], _fmt(e["value"]), e["unit"], tail))
        elif e["wired"]:
            out.append("# %s" % tail)
            out.append("%s=%s" % (e["target"], _fmt(e["value"])))
        else:
            out.append("# %s" % tail)
            out.append("# %s=%s   (proposed, not wired yet)" % (e["target"], _fmt(e["value"])))
    return "\n".join(out) + "\n"

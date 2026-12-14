"""Cross tester comparison of bench metrics, with outliers by modified z score."""
import statistics

from .report import ReportError, bench_summary, scalar

Z_LIMIT = 3.5
RELATIVE_BAND = 0.20   # used when MAD is 0
MIN_TESTERS = 3        # fewer values than this are never flagged


def find_outliers(values):
    """values: dict key -> number. Returns (median, [{key, value, z}])."""
    if not values:
        return None, []
    nums = list(values.values())
    med = statistics.median(nums)
    out = []
    if len(nums) < MIN_TESTERS:
        return med, out
    mad = statistics.median([abs(x - med) for x in nums])
    for key, x in values.items():
        if mad == 0:
            flagged = abs(x - med) > RELATIVE_BAND * abs(med)
            z = None
        else:
            z = 0.6745 * (x - med) / mad
            flagged = abs(z) > Z_LIMIT
        if flagged:
            out.append({"key": key, "value": x, "z": None if z is None else round(z, 2)})
    return med, out


def tester_values(bundles):
    """tester -> metric name -> median over that tester's bench bundles, plus units."""
    per = {}
    units = {}
    for b in bundles:
        if b.kind != "bench":
            continue
        s = bench_summary(b.records)
        for name, row in s.items():
            units[name] = row["unit"]
            v = scalar(s, name)
            if v is not None:
                per.setdefault(b.tester, {}).setdefault(name, []).append(v)
    return {t: {n: statistics.median(v) for n, v in d.items()} for t, d in per.items()}, units


def compare(bundles):
    if not bundles:
        raise ReportError("no bundles given")
    by_board = {}
    for b in bundles:
        by_board.setdefault(b.board, []).append(b)
    boards = {}
    for board, group in by_board.items():
        tv, units = tester_values(group)
        names = []
        for d in tv.values():
            for n in d:
                if n not in names:
                    names.append(n)
        rows = {}
        for n in names:
            vals = {t: d[n] for t, d in tv.items() if n in d}
            med, outl = find_outliers(vals)
            rows[n] = {"unit": units.get(n), "by_tester": vals, "median": med,
                       "outliers": [{"tester": o["key"], "value": o["value"], "z": o["z"]} for o in outl]}
        boards[board] = {"testers": sorted(tv), "metrics": rows}
    cross = None
    if len(boards) > 1:
        cross = {}
        for board, info in boards.items():
            for n, row in info["metrics"].items():
                cross.setdefault(n, {})[board] = row["median"]
    return {"boards": boards, "across_boards": cross}


def _fmt(v):
    if v is None:
        return "-"
    if isinstance(v, float):
        return ("%.3f" % v).rstrip("0").rstrip(".")
    return str(v)


def format_text(result):
    out = []
    for board, info in result["boards"].items():
        testers = info["testers"]
        out.append("Board %s, %d tester(s). A star marks an outlier." % (board, len(testers)))
        head = ["metric", "unit", "median"] + [t[:8] for t in testers]
        rows = [head]
        for n, row in info["metrics"].items():
            flagged = {o["tester"] for o in row["outliers"]}
            cells = [n, row["unit"] or "", _fmt(row["median"])]
            for t in testers:
                v = row["by_tester"].get(t)
                cells.append(_fmt(v) + ("*" if t in flagged else ""))
            rows.append(cells)
        widths = [max(len(r[i]) for r in rows) for i in range(len(head))]
        for r in rows:
            out.append("  ".join(c.ljust(widths[i]) for i, c in enumerate(r)).rstrip())
        out.append("")
    if result["across_boards"]:
        boards = list(result["boards"])
        out.append("Across boards (board median per metric)")
        rows = [["metric"] + boards]
        for n, d in result["across_boards"].items():
            rows.append([n] + [_fmt(d.get(b)) for b in boards])
        widths = [max(len(r[i]) for r in rows) for i in range(len(rows[0]))]
        for r in rows:
            out.append("  ".join(c.ljust(widths[i]) for i, c in enumerate(r)).rstrip())
    return "\n".join(out) + "\n"

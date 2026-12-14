"""Command line: mfdiag check, bundle, verify, report, compare, profile, ppk2, synth."""
import argparse
import json
import sys
from pathlib import Path

import mfbrand

from . import bundle as bundle_mod
from . import compare as compare_mod
from . import ppk2 as ppk2_mod
from . import profile as profile_mod
from . import report as report_mod
from . import synth as synth_mod
from .parser import looks_like_bundle, parse_bundle, parse_dump
from .schemacheck import check, format_problem


def _say(*a):
    print(*a)


def _err(*a):
    print(*a, file=sys.stderr)


def _check_bundle_text(text, label):
    problems = list(bundle_mod.verify_bundle(text))
    b = parse_bundle(text)
    schema = [format_problem(p) for p in check(b.all_records)]
    for p in problems + schema:
        _err("%s: %s" % (label, p))
    return not (problems or schema)


def cmd_check(args):
    text = bundle_mod.read_text(args.file)
    if looks_like_bundle(text):
        ok = _check_bundle_text(text, args.file)
        if ok:
            _say("%s: bundle ok" % args.file)
        return 0 if ok else 1
    d = parse_dump(text)
    for w in d.warnings:
        _err("%s: warning: %s" % (args.file, w))
    for e in d.errors:
        _err("%s: error: %s" % (args.file, e))
    problems = [format_problem(p) for p in check(d.records)] if d.records else []
    for p in problems:
        _err("%s: %s" % (args.file, p))
    if d.ok and not problems:
        _say("%s: dump ok, %d records, crc ok" % (args.file, len(d.records)))
        return 0
    return 1


def cmd_bundle(args):
    d = parse_dump(bundle_mod.read_text(args.dump))
    for w in d.warnings:
        _err("warning: " + w)
    if not d.ok:
        for e in d.errors:
            _err("error: " + e)
        return 1
    try:
        tester = bundle_mod.get_tester_id(args.tester)
        text = bundle_mod.make_bundle(d.records, tester, args.created, args.keep_clips)
    except ValueError as exc:
        _err("error: %s" % exc)
        return 1
    out = args.output or str(Path(args.dump).with_suffix(".mfdiag"))
    bundle_mod.write_bundle(out, text)
    _say("wrote %s (tester %s)" % (out, tester))
    return 0 if _check_bundle_text(text, out) else 1


def cmd_verify(args):
    ok = True
    for f in args.bundles:
        good = _check_bundle_text(bundle_mod.read_text(f), f)
        if good:
            _say("%s: ok" % f)
        ok = ok and good
    return 0 if ok else 1


def _load(paths):
    return [report_mod.load_bundle(p) for p in paths]


def cmd_report(args):
    labels = report_mod.read_labels(args.labels) if args.labels else None
    rep = report_mod.report(_load(args.bundles), labels)
    if args.json:
        _say(json.dumps(rep, indent=1))
    else:
        sys.stdout.write(report_mod.format_text(rep))
    return 0


def cmd_compare(args):
    res = compare_mod.compare(_load(args.bundles))
    if args.json:
        _say(json.dumps(res, indent=1))
    else:
        sys.stdout.write(compare_mod.format_text(res))
    return 0


def cmd_profile(args):
    prof = profile_mod.build_profile(_load(args.bundles), allow_sim=args.allow_sim)
    if args.format == "conf":
        sys.stdout.write(profile_mod.format_conf(prof))
    else:
        _say(json.dumps(prof, indent=1))
    return 0


def cmd_ppk2(args):
    out = args.output or str(Path(args.bundle).with_suffix(".ppk2.mfdiag"))
    info = ppk2_mod.apply_capture_file(args.bundle, args.capture, out, offset_s=args.offset or 0.0,
                                       auto=args.auto_align, ina219=args.ina219)
    _say("wrote %s, offset %s s, %d phase(s) filled" % (out, info["offset_s"], info["phases_filled"]))
    if "improvement" in info:
        _say("auto align improved the within phase variance by %.0f percent" % (info["improvement"] * 100))
    return 0


def cmd_synth(args):
    if args.what == "bench":
        recs = synth_mod.synth_bench(args.board, args.tester, args.seed, synth_mod.builtin_base(args.board))
    else:
        recs = synth_mod.synth_log(args.board, args.tester, args.seed, args.hours)
    out = args.output
    if out.endswith(".mfdiag"):
        bundle_mod.write_bundle(out, synth_mod.synth_bundle(recs, args.tester))
    else:
        bundle_mod.write_bundle(out, synth_mod.render_dump(recs))
    _say("wrote " + out)
    return 0


def build_parser():
    p = argparse.ArgumentParser(prog="mfdiag", description=mfbrand.load()["name"] + " field diagnostics tools")
    sub = p.add_subparsers(dest="cmd", required=True)

    c = sub.add_parser("check", help="check a raw dump or a bundle")
    c.add_argument("file")
    c.set_defaults(fn=cmd_check)

    c = sub.add_parser("bundle", help="make a bundle from a raw dump")
    c.add_argument("dump")
    c.add_argument("-o", "--output")
    c.add_argument("--tester", help="a 32 hex tester id (default: the stored one)")
    c.add_argument("--keep-clips", action="store_true")
    c.add_argument("--created", help=argparse.SUPPRESS)
    c.set_defaults(fn=cmd_bundle)

    c = sub.add_parser("verify", help="verify bundles")
    c.add_argument("bundles", nargs="+")
    c.set_defaults(fn=cmd_verify)

    c = sub.add_parser("report", help="report for one board")
    c.add_argument("bundles", nargs="+")
    c.add_argument("--json", action="store_true")
    c.add_argument("--labels", help="labels.csv with the header boot,from_s,to_s")
    c.set_defaults(fn=cmd_report)

    c = sub.add_parser("compare", help="compare testers")
    c.add_argument("bundles", nargs="+")
    c.add_argument("--json", action="store_true")
    c.set_defaults(fn=cmd_compare)

    c = sub.add_parser("profile", help="suggest a board profile")
    c.add_argument("bundles", nargs="+")
    c.add_argument("--format", choices=("json", "conf"), default="json")
    c.add_argument("--allow-sim", action="store_true")
    c.set_defaults(fn=cmd_profile)

    c = sub.add_parser("ppk2", help="fill phase currents from a capture")
    c.add_argument("bundle")
    c.add_argument("capture")
    c.add_argument("-o", "--output")
    g = c.add_mutually_exclusive_group()
    g.add_argument("--offset", type=float, help="seconds into the capture where the first phase starts")
    g.add_argument("--auto-align", action="store_true")
    c.add_argument("--ina219", action="store_true", help="the capture is time_s,current_ma")
    c.set_defaults(fn=cmd_ppk2)

    c = sub.add_parser("synth", help="make synthetic data")
    c.add_argument("what", choices=("bench", "log"))
    c.add_argument("-o", "--output", required=True, help="a .mfdiag file or a raw dump")
    c.add_argument("--board", default="xiao_sense")
    c.add_argument("--tester", default="demo")
    c.add_argument("--seed", type=int, default=1)
    c.add_argument("--hours", type=float, default=6.0)
    c.set_defaults(fn=cmd_synth)
    return p


def main(argv=None):
    parser = build_parser()
    try:
        args = parser.parse_args(argv)
    except SystemExit as exc:
        return 2 if exc.code not in (0, None) else 0
    try:
        return args.fn(args)
    except (report_mod.ReportError, OSError, ValueError) as exc:
        _err("error: %s" % exc)
        return 1

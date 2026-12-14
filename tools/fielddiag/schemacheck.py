"""A small validator for the field diagnostics records (no jsonschema needed).

check(records) returns a list of {"line": n, "msg": text}. The line is the 1 based position of the
record in the list. web/bench/mfdiag.js implements the same checks with the same messages.
"""
import json
import math
import re
from pathlib import Path

from .parser import fmt_number

SCHEMA_PATH = Path(__file__).resolve().parent / "schema.json"
_schema = None

TYPE_WORDS = {"int": "an integer", "num": "a number", "str": "a string", "bool": "a boolean",
              "obj": "an object", "arr": "an array"}


def load_schema():
    global _schema
    if _schema is None:
        _schema = json.loads(SCHEMA_PATH.read_text(encoding="utf-8"))
    return _schema


def metric_table(schema=None):
    schema = schema or load_schema()
    return {m["name"]: m for m in schema["metrics"]}


def _is_num(v):
    return isinstance(v, (int, float)) and not isinstance(v, bool) and math.isfinite(v)


def _spec_fields(spec, schema):
    if "like" in spec:
        return schema["kinds"][spec["like"]]["fields"]
    return spec.get("f", {})


def _validate_value(v, spec, path, out, schema):
    if v is None:
        if not spec.get("null"):
            out.append("field '%s' must not be null" % path)
        return
    t = spec["t"]
    good = False
    if t == "int":
        good = _is_num(v) and float(v).is_integer()
    elif t == "num":
        good = _is_num(v)
    elif t == "str":
        good = isinstance(v, str)
    elif t == "bool":
        good = isinstance(v, bool)
    elif t == "obj":
        good = isinstance(v, dict)
    elif t == "arr":
        good = isinstance(v, list)
    if not good:
        out.append("field '%s' must be %s" % (path, TYPE_WORDS[t]))
        return
    if t == "obj":
        _validate_obj(v, _spec_fields(spec, schema), path, out, schema, False)
        return
    if t == "arr":
        for i, item in enumerate(v):
            _validate_value(item, spec["items"], "%s[%d]" % (path, i), out, schema)
        return
    if "enum" in spec and v not in spec["enum"]:
        out.append("field '%s' must be one of %s" % (path, ", ".join(spec["enum"])))
    if t in ("int", "num"):
        if "min" in spec and v < spec["min"]:
            out.append("field '%s' is %s, below the minimum %s" % (path, fmt_number(v), fmt_number(spec["min"])))
        if "max" in spec and v > spec["max"]:
            out.append("field '%s' is %s, above the maximum %s" % (path, fmt_number(v), fmt_number(spec["max"])))
    if "re" in spec and not re.fullmatch(spec["re"], v):
        out.append("field '%s' has the wrong form" % path)


def _validate_obj(obj, fields, path, out, schema, top):
    for key, val in obj.items():
        if top and key == "k":
            continue
        p = "%s.%s" % (path, key) if path else key
        if key not in fields:
            out.append("unknown field '%s'" % p)
        else:
            _validate_value(val, fields[key], p, out, schema)
    for key, spec in fields.items():
        if spec.get("req") and key not in obj:
            out.append("missing field '%s'" % (("%s.%s" % (path, key)) if path else key))


def check(records, schema=None):
    schema = schema or load_schema()
    kinds = schema["kinds"]
    table = metric_table(schema)
    problems = []

    def add(line, msg):
        problems.append({"line": line, "msg": msg})

    if not records:
        add(0, "no records")
        return problems
    first = records[0]
    is_bundle = isinstance(first, dict) and first.get("k") == "manifest"
    mode = None
    if is_bundle:
        mode = first.get("kind")
    elif isinstance(first, dict) and first.get("k") == "hdr":
        mode = first.get("mode")
    else:
        add(1, "the first record must be hdr")
    last = len(records) - 1
    seen = set()
    done_line = None
    for i, rec in enumerate(records):
        line = i + 1
        if not isinstance(rec, dict):
            add(line, "the record is not an object")
            continue
        k = rec.get("k")
        if not isinstance(k, str) or k not in kinds:
            add(line, "unknown kind '%s'" % k if isinstance(k, str) else "the record has no kind")
            continue
        spec = kinds[k]
        out = []
        _validate_obj(rec, spec["fields"], "", out, schema, True)
        for m in out:
            add(line, m)
        if k == "hdr" and (i > 0 or is_bundle):
            add(line, "hdr must be exactly one and first")
        if k == "manifest" and (i > 0 or not is_bundle):
            add(line, "manifest must be the first record of a bundle only")
        if k == "trailer" and (i != last or not is_bundle):
            add(line, "trailer must be the last record of a bundle only")
        side = spec.get("side")
        if side and mode in ("bench", "log") and side != mode:
            add(line, "a %s record does not belong in a %s dump" % (k, mode))
        if k == "done":
            if done_line is not None:
                add(line, "more than one done record")
            done_line = line
            if i != last - (1 if is_bundle else 0):
                add(line, "done must be the last record")
        if k in ("metric", "stat", "skip"):
            name = rec.get("name")
            seen.add(name)
            m = table.get(name) if isinstance(name, str) else None
            if m is None:
                add(line, "unknown metric '%s'" % (name,))
            elif k == "skip":
                pass
            elif m["kind"] != k:
                add(line, "'%s' is a %s, not a %s" % (name, m["kind"], k))
            else:
                if rec.get("u") != m["unit"]:
                    add(line, "'%s' has unit '%s', expected '%s'" % (name, rec.get("u"), m["unit"]))
                fields = ["v"] if k == "metric" else ["min", "med", "p95", "max", "mean"]
                for f in fields:
                    v = rec.get(f)
                    if _is_num(v) and (v < m["min"] or v > m["max"]):
                        add(line, "'%s' %s is %s, outside %s to %s" % (
                            name, f, fmt_number(v), fmt_number(m["min"]), fmt_number(m["max"])))
                if k == "stat":
                    q = [rec.get(f) for f in ("min", "med", "p95", "max")]
                    if all(_is_num(x) for x in q):
                        if not (q[0] <= q[1] <= q[2] <= q[3]):
                            add(line, "stat '%s' is out of order (min <= med <= p95 <= max)" % name)
                        mean = rec.get("mean")
                        if _is_num(mean) and (mean < q[0] or mean > q[3]):
                            add(line, "stat '%s' has a mean outside min to max" % name)
    if is_bundle and not any(isinstance(r, dict) and r.get("k") == "trailer" for r in records):
        add(len(records), "the bundle has no trailer")
    if mode == "bench" and done_line is not None:
        for name, m in table.items():
            if m["required"] and name not in seen:
                add(done_line, "required metric '%s' is missing" % name)
    return problems


def format_problem(p):
    return "record %d: %s" % (p["line"], p["msg"]) if p["line"] else p["msg"]

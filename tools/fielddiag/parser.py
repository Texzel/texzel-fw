"""Read raw captures and bundles, and the one JSON writer shared with the web page.

Number rule (the same in web/bench/mfdiag.js): an integer valued number prints without a decimal
point, any other number prints in fixed notation with at most six decimals and no trailing zeros.
There is no exponent form and no negative zero. Strings go through json.dumps(ensure_ascii=False).
"""
import json
import math
import re
import zlib

BEGIN_RE = re.compile(r"MFDIAG-BEGIN\s+(\d+)\s*$")
END_RE = re.compile(r"MFDIAG-END\s+crc=([0-9a-fA-F]{8})\s+lines=(\d+)\s*$")


def crc32_hex(data):
    return "%08x" % (zlib.crc32(data) & 0xFFFFFFFF)


def fmt_number(x):
    if isinstance(x, bool):
        raise TypeError("a boolean is not a number")
    if isinstance(x, int):
        return str(x)
    if not math.isfinite(x):
        raise ValueError("not a finite number")
    if x == int(x) and abs(x) < 1e15:
        return str(int(x))
    text = format(x, ".6f").rstrip("0").rstrip(".")
    if text in ("", "-0"):
        return "0"
    return text


def dumps(value):
    """Canonical compact JSON: key order as given, separators ',' and ':'."""
    if value is None:
        return "null"
    if value is True:
        return "true"
    if value is False:
        return "false"
    if isinstance(value, (int, float)):
        return fmt_number(value)
    if isinstance(value, str):
        return json.dumps(value, ensure_ascii=False)
    if isinstance(value, (list, tuple)):
        return "[" + ",".join(dumps(v) for v in value) + "]"
    if isinstance(value, dict):
        return "{" + ",".join(json.dumps(str(k), ensure_ascii=False) + ":" + dumps(v)
                              for k, v in value.items()) + "}"
    raise TypeError("cannot serialise %r" % (type(value),))


def _bad_constant(name):
    raise ValueError("non finite number " + name)


def loads(line):
    return json.loads(line, parse_constant=_bad_constant)


def lines_bytes(lines):
    """The bytes the crc covers: every line followed by a newline."""
    return b"".join(line.encode("utf-8") + b"\n" for line in lines)


class Dump:
    """The result of reading a raw capture."""

    def __init__(self):
        self.records = []
        self.lines = []
        self.warnings = []
        self.errors = []
        self.crc_ok = None
        self.complete = False
        self.dumps_seen = 0

    @property
    def ok(self):
        return not self.errors


def parse_dump(text):
    """Return the records of the LAST complete dump in a raw capture."""
    result = Dump()
    blocks = []
    current = None
    for raw in text.split("\n"):
        line = raw.rstrip("\r")
        m = BEGIN_RE.search(line)
        if m:
            if current is not None:
                blocks.append(current)
            current = {"fmt": int(m.group(1)), "lines": [], "end": None}
            continue
        m = END_RE.search(line)
        if m:
            if current is not None:
                current["end"] = (m.group(1).lower(), int(m.group(2)))
                blocks.append(current)
                current = None
            continue
        if current is not None and line.startswith("{"):
            current["lines"].append(line)
    if current is not None:
        blocks.append(current)
    result.dumps_seen = len(blocks)

    complete = [b for b in blocks if b["end"] is not None]
    if not complete:
        if blocks:
            result.errors.append("the dump was cut off before MFDIAG-END")
        else:
            result.errors.append("no MFDIAG-BEGIN found in the capture")
        return result
    chosen = complete[-1]
    if blocks[-1] is not chosen:
        result.warnings.append("a later dump was cut off, using the last complete one")
    if len(complete) > 1:
        result.warnings.append("%d dumps found, using the last complete one" % len(complete))
    if chosen["fmt"] != 1:
        result.warnings.append("dump format %d, this tool knows format 1" % chosen["fmt"])
    result.complete = True
    result.lines = chosen["lines"]
    want_crc, want_lines = chosen["end"]
    if len(result.lines) != want_lines:
        result.errors.append("line count mismatch: the end marker says %d, found %d"
                             % (want_lines, len(result.lines)))
    got_crc = crc32_hex(lines_bytes(result.lines))
    result.crc_ok = got_crc == want_crc
    if not result.crc_ok:
        result.errors.append("bad crc: the end marker says %s, the lines give %s" % (want_crc, got_crc))
    for i, line in enumerate(result.lines):
        try:
            rec = loads(line)
        except ValueError as exc:
            result.errors.append("record %d is not valid JSON (%s)" % (i + 1, exc))
            continue
        if not isinstance(rec, dict):
            result.errors.append("record %d is not an object" % (i + 1))
            continue
        result.records.append(rec)
    first = result.records[0] if result.records else None
    if first and first.get("k") == "hdr" and first.get("mode") == "bench":
        if not any(r.get("k") == "done" for r in result.records):
            result.warnings.append("the run was cut short: there is no done record")
    return result


class Bundle:
    """A parsed .mfdiag bundle."""

    def __init__(self):
        self.manifest = None
        self.trailer = None
        self.records = []      # the records between manifest and trailer
        self.lines = []        # every line, as text
        self.errors = []
        self.text_ends_with_newline = True

    @property
    def all_records(self):
        out = []
        if self.manifest is not None:
            out.append(self.manifest)
        out.extend(self.records)
        if self.trailer is not None:
            out.append(self.trailer)
        return out

    @property
    def tester(self):
        return (self.manifest or {}).get("tester")

    @property
    def source(self):
        return (self.manifest or {}).get("source") or {}

    @property
    def board(self):
        return self.source.get("board")

    @property
    def kind(self):
        return (self.manifest or {}).get("kind")


def looks_like_bundle(text):
    for line in text.split("\n"):
        if line.strip():
            return line.startswith('{"k":"manifest"')
    return False


def parse_bundle(text):
    """Split a bundle into manifest, records and trailer, with structural errors."""
    b = Bundle()
    if text == "":
        b.errors.append("the bundle is empty")
        return b
    b.text_ends_with_newline = text.endswith("\n")
    if not b.text_ends_with_newline:
        b.errors.append("the bundle does not end with a newline")
    raw = text.split("\n")
    if raw and raw[-1] == "":
        raw.pop()
    b.lines = [r.rstrip("\r") for r in raw]
    recs = []
    for i, line in enumerate(b.lines):
        try:
            rec = loads(line)
        except ValueError as exc:
            b.errors.append("line %d is not valid JSON (%s)" % (i + 1, exc))
            recs.append(None)
            continue
        if not isinstance(rec, dict):
            b.errors.append("line %d is not an object" % (i + 1))
            recs.append(None)
            continue
        recs.append(rec)
    if recs and recs[0] is not None and recs[0].get("k") == "manifest":
        b.manifest = recs[0]
    else:
        b.errors.append("the first line is not a manifest")
    if len(recs) > 1 and recs[-1] is not None and recs[-1].get("k") == "trailer":
        b.trailer = recs[-1]
        middle = recs[1:-1]
    else:
        b.errors.append("the last line is not a trailer")
        middle = recs[1:]
    b.records = [r for r in middle if r is not None]
    return b

"""Raw dump to .mfdiag bundle, with the privacy rules of docs/diagnostics.md.

Kept: only fields the schema names. Removed: device_id, anything address shaped (Bluetooth
addresses, UUIDs, hex runs of 12 or more digits) in every string, and clip records unless
keep_clips is set and the header said clips true. web/bench/mfdiag.js does the same.
"""
import datetime
import os
import re
import secrets
from pathlib import Path

from . import TOOL
from .parser import crc32_hex, dumps, lines_bytes, parse_bundle, loads
from .schemacheck import load_schema

REMOVED = "[removed]"
_UUID = re.compile(r"[0-9A-Fa-f]{8}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{12}")
_MAC = re.compile(r"(?<![0-9A-Fa-f])[0-9A-Fa-f]{2}(?:[:-][0-9A-Fa-f]{2}){5}(?![0-9A-Fa-f])")
_DOTTED = re.compile(r"(?<![0-9A-Fa-f])[0-9A-Fa-f]{4}(?:\.[0-9A-Fa-f]{4}){2}(?![0-9A-Fa-f])")
_LONGHEX = re.compile(r"[0-9A-Fa-f]{12,}")
_TESTER = re.compile(r"[0-9a-f]{32}")
NO_SCRUB = {"b64"}


def scrub(text):
    for rx in (_UUID, _MAC, _DOTTED, _LONGHEX):
        text = rx.sub(REMOVED, text)
    return text


def _filter_value(v, spec, schema, key=None):
    """Return (keep, value) for one value against its spec."""
    if v is None:
        return (True, None) if spec.get("null") else (False, None)
    t = spec["t"]
    if t == "obj":
        if not isinstance(v, dict):
            return False, None
        return True, _filter_obj(v, _fields(spec, schema), schema, False)
    if t == "arr":
        if not isinstance(v, list):
            return False, None
        items = []
        for item in v:
            keep, val = _filter_value(item, spec["items"], schema)
            if keep:
                items.append(val)
        return True, items
    if isinstance(v, (dict, list)):
        return False, None
    if isinstance(v, str):
        return True, (v if key in NO_SCRUB else scrub(v))
    return True, v


def _fields(spec, schema):
    if "like" in spec:
        return schema["kinds"][spec["like"]]["fields"]
    return spec.get("f", {})


def _filter_obj(obj, fields, schema, top):
    out = {}
    for key, val in obj.items():
        if top and key == "k":
            out[key] = val
            continue
        if key not in fields:
            continue
        keep, v = _filter_value(val, fields[key], schema, key)
        if keep:
            out[key] = v
    return out


def filter_record(rec, schema=None):
    """Keep only schema fields of a record, or return None for a kind that is not a record kind."""
    schema = schema or load_schema()
    k = rec.get("k") if isinstance(rec, dict) else None
    spec = schema["kinds"].get(k) if isinstance(k, str) else None
    if spec is None or k in ("hdr", "manifest", "trailer"):
        return None
    return _filter_obj(rec, spec["fields"], schema, True)


def new_tester_id():
    return secrets.token_hex(16)


def tester_home():
    return Path(os.environ.get("FIELDDIAG_HOME") or (Path.home() / ".config" / "fielddiag"))


def get_tester_id(tester=None, home=None):
    """The id given, else the one stored in $FIELDDIAG_HOME/tester_id, made on first use."""
    if tester:
        tester = tester.strip().lower()
        if not _TESTER.fullmatch(tester):
            raise ValueError("a tester id is 32 hex characters")
        return tester
    home = Path(home) if home else tester_home()
    path = home / "tester_id"
    try:
        stored = path.read_text(encoding="utf-8").strip().lower()
        if _TESTER.fullmatch(stored):
            return stored
    except OSError:
        pass
    ident = new_tester_id()
    home.mkdir(parents=True, exist_ok=True)
    path.write_text(ident + "\n", encoding="utf-8")
    return ident


def utc_date():
    return datetime.datetime.now(datetime.timezone.utc).date().isoformat()


def finish_bundle(lines):
    """Append the trailer to the given manifest and record lines and return the bundle text."""
    crc = crc32_hex(lines_bytes(lines))
    trailer = dumps({"k": "trailer", "lines": len(lines), "crc32": crc})
    return "\n".join(list(lines) + [trailer]) + "\n"


def make_bundle(records, tester, created=None, keep_clips=False):
    """records is a parsed raw dump (hdr first). Returns the bundle text."""
    schema = load_schema()
    if not records or not isinstance(records[0], dict) or records[0].get("k") != "hdr":
        raise ValueError("the dump has no hdr record first")
    hdr = records[0]
    keep = bool(keep_clips) and hdr.get("clips") is True
    source = _filter_obj({k: v for k, v in hdr.items() if k != "k"},
                         schema["kinds"]["hdr"]["fields"], schema, False)
    manifest = {"k": "manifest", "mfdiag": 1, "kind": hdr.get("mode"), "tester": tester,
                "created": created or utc_date(), "tool": TOOL, "source": source,
                "opt": {"clips": keep}}
    lines = [dumps(manifest)]
    for rec in records[1:]:
        if isinstance(rec, dict) and rec.get("k") == "clip" and not keep:
            continue
        kept = filter_record(rec, schema)
        if kept is not None:
            lines.append(dumps(kept))
    return finish_bundle(lines)


def write_bundle(path, text):
    with open(path, "w", encoding="utf-8", newline="\n") as fh:
        fh.write(text)


def read_text(path):
    with open(path, "r", encoding="utf-8", newline="") as fh:
        return fh.read()


def read_bundle(path):
    """Parse a bundle file. Returns a parser.Bundle (see verify_bundle for the integrity check)."""
    return parse_bundle(read_text(path))


def verify_bundle(text):
    """Return a list of problems with the bundle's structure, line count and crc."""
    b = parse_bundle(text)
    errors = list(b.errors)
    if b.trailer is not None:
        body = b.lines[:-1]
        if b.trailer.get("lines") != len(body):
            errors.append("the trailer says %s lines, the bundle has %d" % (b.trailer.get("lines"), len(body)))
        got = crc32_hex(lines_bytes(body))
        if b.trailer.get("crc32") != got:
            errors.append("bad crc: the trailer says %s, the lines give %s" % (b.trailer.get("crc32"), got))
    return errors


def rewrite_bundle(bundle, records):
    """Return bundle text for the same manifest with new middle records."""
    lines = [dumps(bundle.manifest)] + [dumps(r) for r in records]
    return finish_bundle(lines)

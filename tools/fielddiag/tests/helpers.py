"""Shared test helpers."""
import copy
import os
import tempfile
from pathlib import Path

from fielddiag import synth
from fielddiag.bundle import make_bundle
from fielddiag.parser import parse_bundle

ROOT = Path(__file__).resolve().parents[3]
CREATED = "2026-11-23"

DEVICE_ID = "0123456789ABCDEF0123"
MAC = "AA:BB:CC:DD:EE:FF"
HEXID = "deadbeefcafe00112233"
PEER_MAC = "11:22:33:44:55:66"


def scratch():
    """A temporary directory under the user's cache, never under /tmp."""
    base = Path(os.environ.get("FIELDDIAG_SCRATCH") or Path.home() / ".cache" / "fielddiag-scratch")
    base.mkdir(parents=True, exist_ok=True)
    return tempfile.TemporaryDirectory(dir=str(base))


def bench_records(board="xiao_sense", tester="t1", seed=1):
    return synth.synth_bench(board, tester, seed, synth.builtin_base(board))


def bundle_of(records, name, keep_clips=False):
    text = make_bundle(records, synth.tester_id(name), CREATED, keep_clips)
    return parse_bundle(text)


def bench_bundle(board, name, seed=1, mutate=None, encoder=None, sim=None):
    recs = bench_records(board, name, seed)
    if encoder:
        recs[0]["encoder"] = encoder
    if sim is not None:
        recs[0]["sim"] = sim
    if mutate:
        mutate(recs)
    return bundle_of(recs, name)


def set_metric(recs, name, value, field="v"):
    for r in recs:
        if r.get("name") == name:
            r[field] = value


def hostile_records(clips=False):
    """A raw dump full of things that must not reach a bundle."""
    recs = copy.deepcopy(bench_records())
    recs[0]["clips"] = clips
    recs[0]["caps"]["device_id"] = DEVICE_ID
    recs[0]["caps"]["relay_id"] = HEXID
    recs[0]["caps"]["name"] = "Alice's pendant"
    recs[0]["extra_secret"] = "position 51.5,-0.12"
    at = len(recs) - 1
    recs.insert(at, {"k": "note", "text": "seen at %s with id %s" % (MAC, HEXID), "who": "alice"})
    recs.insert(at, {"k": "skip", "name": "ble.throughput_kbps", "why": "peer %s id %s" % (PEER_MAC, DEVICE_ID.lower())})
    recs.insert(at, {"k": "clip", "b": 1, "t": 5, "why": "onset", "fmt": "opus16", "ms": 2000, "b64": "QUJDREVGR0g="})
    return recs

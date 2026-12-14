"""Reads the brand source, brand/brand.json. Every user facing name in this repository comes from there.

A test selects another brand with the environment variable MF_BRAND_FILE or the `path` argument.
"""
import json
import os
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DEFAULT = ROOT / "brand" / "brand.json"


def load(path=None):
    chosen = path or os.environ.get("MF_BRAND_FILE") or DEFAULT
    with open(chosen, encoding="utf-8") as fh:
        brand = json.load(fh)
    for key in ("name", "short_name", "slug", "domain", "ble_name", "mark", "colors"):
        if key not in brand:
            raise ValueError("%s has no member %s" % (chosen, key))
    return brand


def ble_prefixes(brand):
    """The advertised names that count as ours: the name of the brand."""
    return [brand["ble_name"]]

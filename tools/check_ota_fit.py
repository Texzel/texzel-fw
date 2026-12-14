#!/usr/bin/env python3
"""Image size and partition checks for the Bluetooth update of the CV1 and the Clip on the stock bootloader (docs/ota-ble.md).

    python3 tools/check_ota_fit.py cv1 clip                    (builds made by tools/mfb in $MF_OUT, default ~/.cache/mf-build)
    python3 tools/check_ota_fit.py --partitions partitions.yml --image zephyr.signed.bin     one pair by hand

The stock bootloader is overwrite only: it copies the second slot over the first one and keeps no old image. What an update needs, from the partition map the build made
(partitions.yml) and the signed image (app/zephyr/zephyr.signed.bin):
  * a first slot (mcuboot_primary) and a second slot (mcuboot_secondary) exist;
  * the signed image fits the second slot, and the first slot, with ONE 4 KiB sector kept for the trailer (overwrite only needs no second sector, no swap area);
  * a headroom of at least 8 KiB is left in the smaller slot, so that the next release does not fail the check by one small change (the number is printed, so the trend is seen);
  * the two slots overlap nothing else in their own flash.
It prints one line per image and one line per fault, and exits 1 when there is a fault. Only cv1 and clip have a Bluetooth update door."""

import argparse
import os
import re
import sys
from pathlib import Path

OUT = Path(os.environ.get("MF_OUT", Path.home() / ".cache" / "mf-build"))
TRAILER = 0x1000                  # one 4 KiB sector for the trailer of an overwrite only bootloader
HEADROOM = 0x2000                 # the least room that must be left
BOARDS = ("cv1", "clip")


def read_partitions(path: Path) -> dict[str, dict[str, str]]:
    """partitions.yml of the partition manager: top level names, two space indented `key: value` lines. No YAML library is needed."""
    parts: dict[str, dict[str, str]] = {}
    cur = None
    for line in path.read_text().splitlines():
        m = re.match(r"^(\w+):\s*$", line)
        if m:
            cur = parts.setdefault(m.group(1), {})
            continue
        m = re.match(r"^  (\w+):\s*(\S+)\s*$", line)
        if m and cur is not None:
            cur[m.group(1)] = m.group(2)
    return parts


def num(part: dict[str, str], key: str) -> int | None:
    v = part.get(key)
    return int(v, 0) if v is not None else None


def check_pair(label: str, partitions: Path, image: Path | None) -> tuple[list[str], str]:
    faults: list[str] = []
    if not partitions.is_file():
        return [f"{label}: no partition map {partitions} (run tools/mfb {label})"], ""
    parts = read_partitions(partitions)
    first, second = parts.get("mcuboot_primary"), parts.get("mcuboot_secondary")
    if first is None or second is None:
        return [f"{label}: the partition map has no mcuboot_primary and mcuboot_secondary"], ""
    fsize, ssize = num(first, "size"), num(second, "size")
    if fsize is None or ssize is None:
        return [f"{label}: the slots have no size in the partition map"], ""
    # The first slot of the partition manager is a span of the pad and the application. Its nominal size can reach past the application into the storage partitions that
    # sit behind it (the CV1 has a file system and the settings there), and the copy of the bootloader would write over them. The image area ends where the application ends.
    app = parts.get("app")
    start = num(first, "address")
    if app is not None and start is not None and num(app, "end_address") is not None and app.get("region") == first.get("region"):
        fsize = min(fsize, num(app, "end_address") - start)
    # the image areas overlap nothing else in their own flash
    area = {"mcuboot_primary": {**first, "end_address": hex(start + fsize) if start is not None else first.get("end_address", "")}}
    spans = [(n, num(p, "address"), num(p, "end_address"), p.get("region")) for n, p in {**parts, **area}.items()
             if n in ("mcuboot_primary", "mcuboot_secondary", "settings_storage", "littlefs_storage", "mcuboot")]
    for i, (n1, a1, e1, r1) in enumerate(spans):
        for n2, a2, e2, r2 in spans[i + 1:]:
            if None in (a1, e1, a2, e2) or r1 != r2:
                continue
            if a1 < e2 and a2 < e1:
                faults.append(f"{label}: {n1} ({a1:#x} to {e1:#x}) overlaps {n2} ({a2:#x} to {e2:#x})")
    if image is None or not image.is_file():
        return faults + [f"{label}: no signed image to measure ({image})"], ""
    size = image.stat().st_size
    smaller = min(fsize, ssize)
    room = smaller - TRAILER
    head = room - size
    if size > room:
        faults.append(f"{label}: the image is {size} bytes. The smaller slot is {smaller} bytes and keeps {TRAILER} for the trailer: the largest image is {room}. It is {-head} bytes too large")
    elif head < HEADROOM:
        faults.append(f"{label}: the image fits, but only {head} bytes are left. The least headroom is {HEADROOM} bytes, so that the next release can still be installed")
    line = (f"{label}: signed image {size} bytes, first slot {fsize:#x} ({first.get('region')}), second slot {ssize:#x} ({second.get('region')}), "
            f"{room} usable, headroom {head} bytes ({100 * size // room} percent used)")
    return faults, line


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(usage="check_ota_fit.py <cv1|clip>... | --partitions FILE --image FILE")
    ap.add_argument("images", nargs="*")
    ap.add_argument("--partitions")
    ap.add_argument("--image")
    a = ap.parse_args(argv)
    faults: list[str] = []
    if a.partitions:
        f, line = check_pair("image", Path(a.partitions), Path(a.image) if a.image else None)
        faults += f
        if line:
            print(line)
    for name in a.images:
        if name not in BOARDS:
            faults.append(f"{name}: no Bluetooth update door (only cv1 and clip)")
            continue
        base = OUT / name
        f, line = check_pair(name, base / "partitions.yml", base / "app" / "zephyr" / "zephyr.signed.bin")
        faults += f
        if line:
            print(line)
    if not a.partitions and not a.images:
        print("usage: check_ota_fit.py <cv1|clip>...", file=sys.stderr)
        return 2
    for f in faults:
        print(f"FAIL {f}")
    return 1 if faults else 0


if __name__ == "__main__":
    sys.exit(main())

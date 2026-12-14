"""Copy the shared protocol fixtures from texzel-proto into tests/fixtures.

    python3 tools/sync_fixtures.py [--from <texzel-proto>/src/texzel_proto/fixtures] [--check]

The fixtures are owned by texzel-proto (`python -m texzel_proto.make_fixtures`), the west project at modules/texzel-proto of the workspace (west.yml). The host tests here rebuild every
message from C structs and compare bytes, so a drift on either side fails a test. `--check` exits 1 if the copy is out of date."""

from __future__ import annotations

import argparse
import filecmp
import os
import shutil
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent.parent
# The west workspace (tools/mfb and tools/mfw use the same variable and default). texzel-proto is its project at modules/texzel-proto (west.yml).
WS = Path(os.environ.get("MF_WS") or Path.home() / "ncs" / "mf-ws335")
DEFAULT_SRC = WS / "modules" / "texzel-proto" / "src" / "texzel_proto" / "fixtures"
DEST = HERE / "tests" / "fixtures"
OWN_DIRS = {"audio", "esp32_i2s", "fielddiag", "motion", "battery"}


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--from", dest="src", type=Path, default=DEFAULT_SRC)
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()
    if not args.src.is_dir():
        print(f"no fixtures at {args.src} (run `west update texzel-proto` in the workspace, or pass --from)")
        return 2
    stale = []
    for path in sorted(p for p in args.src.rglob("*") if p.is_file()):
        rel = path.relative_to(args.src)
        target = DEST / rel
        if not target.exists() or not filecmp.cmp(path, target, shallow=False):
            stale.append(str(rel))
            if not args.check:
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(path, target)
    for old in sorted(p for p in DEST.rglob("*") if p.is_file()) if DEST.exists() else []:
        if old.relative_to(DEST).parts[0] in OWN_DIRS:
            continue                       # the test audio, the recorded register sequences and the diagnostics fixtures belong to this repo
        if not (args.src / old.relative_to(DEST)).exists():
            stale.append(f"{old.relative_to(DEST)} (removed upstream)")
            if not args.check:
                old.unlink()
    if stale:
        print(("out of date: " if args.check else "updated: ") + ", ".join(stale))
    return 1 if (stale and args.check) else 0


if __name__ == "__main__":
    sys.exit(main())

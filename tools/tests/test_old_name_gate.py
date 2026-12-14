"""The strict gate. The previous product name is written nowhere in this repository, in a file or in a file name.

Every tracked file is read as bytes, case blind. The only text that may hold the name is the proper name of the upstream project
and the lines of its MIT licence and attribution (legally required). The test itself holds the name only as bytes.

    python3 tools/tests/test_old_name_gate.py        (ctest runs it as `old_name_gate`)
"""
import subprocess
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
OLD = bytes.fromhex("6d656d726969")  # the previous name, as bytes
ALLOWED_PHRASES = (b"simplee-labs/" + OLD,)  # the proper name of the upstream project
# the MIT copyright line of the earlier fork ("<old name> contributors") is required by its licence. It may stand in these two files only.
NOTICE_FILES = ("NOTICE", "THIRD_PARTY_NOTICES.md")
NOTICE_PHRASES = (OLD + b" contributors",)


def _strip(line, phrases):
    for phrase in phrases:
        line = line.replace(phrase, b"")
    return line


def tracked():
    out = subprocess.run(["git", "-C", str(ROOT), "ls-files", "-z"], capture_output=True, check=True).stdout
    return [p.decode() for p in out.split(b"\0") if p]


class OldNameGate(unittest.TestCase):
    def test_no_tracked_file_name_holds_the_old_name(self):
        bad = [p for p in tracked() if OLD in p.lower().encode()]
        self.assertEqual(bad, [], "File names with the old name")

    def test_no_tracked_file_holds_the_old_name(self):
        bad = []
        for rel in tracked():
            path = ROOT / rel
            if not path.is_file() or path.is_symlink():
                continue
            raw = path.read_bytes().lower()
            data = raw
            phrases = ALLOWED_PHRASES + (NOTICE_PHRASES if path.name in NOTICE_FILES else ())
            for phrase in phrases:
                data = data.replace(phrase, b"")
            if OLD in data:
                first = next(n for n, line in enumerate(raw.split(b"\n"), 1) if OLD in _strip(line, phrases))
                bad.append("%s:%d" % (rel, first))
        self.assertEqual(bad, [], "Files with the old name (first line of each)")


if __name__ == "__main__":
    unittest.main()

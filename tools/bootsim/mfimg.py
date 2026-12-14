"""Signed update images of the CV1 and the Clip on the stock bootloader, and a handle on mfbootsim (docs/update-tests.md).

What goes into a signed image is fixed by the board's build, so this module holds the same numbers the builds use (the imgtool command lines in
`<build>/app/build.ninja`: header size, alignment, slot size, key) and signs with imgtool, the same tool the builds run. A board's signed image made
here from the build's own `zephyr.bin` carries the same header as the `zephyr.signed.bin` of its build (tests check it).

Keys: the stock bootloaders trust MCUboot's public RSA sample key. A wrong key is a throwaway key made for the run. No key of ours exists or is read here.

Run `python3 tools/bootsim/mfimg.py sign BOARD VERSION OUT` to make one image by hand."""

from __future__ import annotations

import json
import os
import shutil
import struct
import subprocess
import sys
from dataclasses import dataclass, field
from pathlib import Path

HOME = Path.home()
OUT = Path(os.environ.get("MF_OUT", HOME / ".cache" / "mf-build"))
PY = os.environ.get("MF_PY", str(HOME / "ncs" / "venv-3.3.0" / "bin" / "python"))
MCUBOOT = Path(os.environ.get("MF_WS", HOME / "ncs" / "mf-ws335")) / "bootloader" / "mcuboot"
IMGTOOL = os.environ.get("MF_IMGTOOL", str(MCUBOOT / "scripts" / "imgtool.py"))
SAMPLE_KEY = MCUBOOT / "root-rsa-2048.pem"
BIN = OUT / "bootsim" / "bin"
MAGIC = 0x96F3B83D


@dataclass
class Part:
    """One image of a board: where its unsigned bytes come from and how imgtool wraps them."""

    raw: str  # relative to $MF_OUT
    slot: int
    flags: list[str] = field(default_factory=list)


@dataclass
class Board:
    name: str
    layout: str | None  # the mfbootsim layout, None where the board's bootloader is not MCUboot
    parts: list[Part]
    header: int = 0x200
    align: int = 4
    note: str = ""


NET_FLAGS = ["--rom-fixed", "0x1008800"]  # the network core image is linked for a fixed address (boards/omi_cv1, the build's own command)

BOARDS: dict[str, Board] = {
    # The stock bootloaders (docs/stock-bootloaders.md): RSA-2048 with the public sample key, no security counter, overwrite only.
    # The CV1's slots are Omi's; the Clip's are Seeed's: application primary 0xea000 and secondary 0xf0000 (the image is signed for the primary slot).
    "cv1stock": Board("cv1stock", "cv1stock", [Part("cv1/app/zephyr/zephyr.bin", 0xF0000), Part("cv1/signed_by_b0_ipc_radio.bin", 0x37800, NET_FLAGS)]),
    "clipstock4k": Board("clipstock4k", "clipstock4k", [Part("clip/app/zephyr/zephyr.bin", 0xEA000), Part("clip/signed_by_b0_ipc_radio.bin", 0x37800, NET_FLAGS)]),
    "clipstock": Board("clipstock", "clipstock", [Part("clip/app/zephyr/zephyr.bin", 0xEA000), Part("clip/signed_by_b0_ipc_radio.bin", 0x37800, NET_FLAGS)]),
}


def run(*cmd: object, **kw) -> subprocess.CompletedProcess:
    return subprocess.run([str(c) for c in cmd], check=True, capture_output=True, text=True, **kw)


def make_key(path: Path, kind: str = "rsa-2048") -> Path:
    """A throwaway signing key (imgtool keygen) for a test: the wrong key, or one of another type."""
    run(PY, IMGTOOL, "keygen", "-k", path, "-t", kind)
    return path


def payload(raw: Path | None, size: int, seed: int) -> bytes:
    """The unsigned bytes: the build's own when they exist, else a repeatable stand in of the size given (the simulator never runs an image)."""
    if raw is not None and raw.exists():
        return raw.read_bytes()
    import random

    return random.Random(seed).randbytes(size)


def sign(board: str, version: str, out: Path, *, part: int = 0, key: Path | None = None, work: Path, raw_bytes: bytes | None = None, unsigned: bool = False, extra: list[str] | None = None, counter: int | None = 1) -> Path:
    """Sign one image of a board with imgtool, the way its build does. `raw_bytes` replaces the build's file (a smaller payload for a long test).
    `version` is imgtool's: 0.2.0 or 0.2.0+5."""
    b = BOARDS[board]
    p = b.parts[part]
    src = work / f"{board}-{part}-raw.bin"
    src.write_bytes(raw_bytes if raw_bytes is not None else payload(OUT / p.raw, 0x8000, part + 1))
    cmd = [PY, IMGTOOL, "sign", "--version", version, "--align", str(b.align), "--slot-size", hex(p.slot), "--pad-header", "--header-size", hex(b.header), *p.flags, *(extra or [])]
    if not unsigned:
        cmd += ["-k", str(key or SAMPLE_KEY)]
    run(*cmd, src, out)
    return out


def header(path_or_bytes) -> dict:
    """The fields of an MCUboot image header (the version is what the server reads)."""
    d = path_or_bytes if isinstance(path_or_bytes, (bytes, bytearray)) else Path(path_or_bytes).read_bytes()[:32]
    magic, load, hdr, prot, size, flags, major, minor, rev, build = struct.unpack("<IIHHIIBBHI", d[:28])
    return {"magic": magic, "hdr_size": hdr, "protected_tlv": prot, "img_size": size, "flags": flags, "version": f"{major}.{minor}.{rev}", "build": build, "ok": magic == MAGIC}


def binary(layout: str) -> Path:
    """The mfbootsim binary for a layout (the overwrite only layouts of the stock bootloaders)."""
    name = {"cv1stock": "cv1stock", "clipstock": "clipstock", "clipstock4k": "clipstock"}[layout]
    p = BIN / f"mfbootsim-{name}"
    if not p.exists():
        raise FileNotFoundError(f"{p}: run tools/bootsim/build")
    return p


class Sim:
    """A simulated board: one folder of flash files and mfbootsim to act on it. Every method returns what mfbootsim printed, as JSON."""

    def __init__(self, layout: str, state: Path, dev0: Path | None = None):
        self.layout, self.state = layout, Path(state)
        self.exe = binary(layout)
        self.dev0 = dev0
        self.state.mkdir(parents=True, exist_ok=True)

    def cmd(self, *args: object, check: bool = True) -> dict:
        extra = ["--dev", f"0={self.dev0}"] if self.dev0 else []
        r = subprocess.run([str(self.exe), self.layout, "--state", str(self.state), *extra, *[str(a) for a in args]], capture_output=True, text=True, timeout=int(os.environ.get("MFIMG_TIMEOUT", "900")))  # a boot that never ends fails the test
        if os.environ.get("MFIMG_STDERR") and r.stderr:
            print(r.stderr, file=sys.stderr)  # MFBOOTSIM_LOG=debug makes MCUboot's own log lines appear here
        if check and r.returncode not in (0, 1):
            raise RuntimeError(f"mfbootsim {args}: {r.stderr.strip()}")
        try:
            out = json.loads(r.stdout.strip().splitlines()[-1]) if r.stdout.strip() else {}
        except json.JSONDecodeError:
            raise RuntimeError(f"mfbootsim {args}: {r.stdout!r} {r.stderr!r}")
        out["_rc"] = r.returncode
        return out

    def init(self):
        return self.cmd("init")

    def put(self, area: str, image: Path):
        return self.cmd("put", area, image)

    def mark(self, area: str, how: str):
        return self.cmd("mark", area, how)

    def boot(self, stop: int = 0, counter: int | None = None):
        return self.cmd("boot", *(["--stop", stop] if stop else []), *(["--counter", counter] if counter is not None else []))

    def swaptype(self, image: int = 0):
        return self.cmd("swaptype", image)

    def info(self, **hash_len: int):
        return self.cmd("info", *[x for k, n in hash_len.items() for x in ("--hash-len", f"{k}={n}")])

    def dump(self, area: str, out: Path):
        self.cmd("dump", area, out)
        return out.read_bytes()

    def sweep(self, step: int = 1, **hash_len: int):
        return self.cmd("sweep", "--step", step, *[x for k, n in hash_len.items() for x in ("--hash-len", f"{k}={n}")])

    def sweep2(self, first: int = 40, second: int = 14, torn: bool = False, **hash_len: int):
        """Two power cuts in a row: after each of the first `first` flash operations of one boot, then after each of the first `second` of the next.
        With `torn` the write a cut stops is half written, as a real flash leaves it (a magic that reads as bad)."""
        return self.cmd("sweep2", "--first", first, "--second", second, *(["--torn"] if torn else []),
                        *[x for k, n in hash_len.items() for x in ("--hash-len", f"{k}={n}")])

    def swapsize(self, area: str, value: int):
        """Overwrite the swap size that the trailer of `area` holds: any number, as a corrupted or never written flash would give."""
        return self.cmd("swapsize", area, hex(value))

    def copy_to(self, other: Path) -> "Sim":
        if other.exists():
            shutil.rmtree(other)
        shutil.copytree(self.state, other)
        return Sim(self.layout, other, self.dev0)


if __name__ == "__main__":
    if len(sys.argv) == 5 and sys.argv[1] == "sign":
        out = Path(sys.argv[4])
        sign(sys.argv[2], sys.argv[3], out, work=out.parent)
        print(json.dumps(header(out)))
    else:
        print(__doc__)
        sys.exit(2)

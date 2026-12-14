#!/usr/bin/env python3
"""A CV1 or Clip build must fit the bootloader that the board ships with, and must carry no bootloader (docs/stock-bootloaders.md).

    check_stock_layout.py <cv1|clip> <build folder>

The numbers below are the stock partition maps. Each has its source in docs/stock-bootloaders.md:
  cv1   Omi: omi/firmware/boards/omi/pm_static.yml and omi/firmware/docs/cv1-manufacturing-and-field-recovery.md (13 flash areas), MCUboot of NCS 2.9.0
  clip  Seeed: modules/respeaker_clip/boards/seeed/clip/pm_static_clip_nrf5340_cpuapp.yml
What is checked in the build folder:
  * the partition map the build made (partitions.yml) has the same address and size for every partition that the bootloader reads;
  * the crash note and the watchdog record are in the reserved RAM area that neither the loader nor the application's own RAM uses (docs/safe-mode.md);
  * the application image is signed for overwrite only (the app's own .config), with the public RSA sample key, and no hardware counter;
  * no bootloader was built or kept: no MCUboot image, no merged.hex, no bootloader hex;
  * the signed application and radio images have the version of the firmware, and hold a hash, a key hash and one RSA-2048 PSS signature, nothing else.
Exit status 1 when anything differs. Needs PyYAML (the NCS Python environment has it)."""

import hashlib
import struct
import subprocess
import sys
from pathlib import Path

import yaml

# name: (address, size)
STOCK = {
    "cv1": {
        "mcuboot": (0x0, 0x10000),
        "mcuboot_pad": (0x10000, 0x200),
        "mcuboot_primary": (0x10000, 0xF0000),
        "mcuboot_primary_app": (0x10200, 0xEFE00),
        "app": (0x10200, 0xE5E00),
        "mcuboot_secondary": (0x0, 0xF0000),
        "mcuboot_primary_1": (0x0, 0x40000),
        "mcuboot_secondary_1": (0xF0000, 0x40000),
        "pcd_sram": (0x20000000, 0x2000),
        "littlefs_storage": (0xF6000, 0x6000),
        "settings_storage": (0xFC000, 0x2000),
        "external_flash": (0x130000, 0xD0000),
    },
    "clip": {
        "mcuboot": (0x0, 0x16000),
        "mcuboot_pad": (0x16000, 0x200),
        "mcuboot_primary": (0x16000, 0xEA000),
        "mcuboot_primary_app": (0x16200, 0xE9E00),
        "mcuboot_secondary": (0x0, 0xF0000),
        "mcuboot_primary_1": (0x0, 0x40000),
        "mcuboot_secondary_1": (0xF0000, 0x40000),
        "lfs_storage": (0x130000, 0x6D0000),
    },
}
# The RAM area of the crash note and the watchdog record (ports/zephyr/mf_wdt.c, docs/safe-mode.md): (address, size, the end of the RAM that the stock loader uses).
#   cv1   Omi's own map gives the loader sram_primary 0x20002000 to 0x2006f000 and keeps the 4 KB area above it for the application (docs/stock-bootloaders.md).
#   clip  Seeed's map names no RAM. The loader's flash simulator array (256 KB) and data end about 0x2004b000 in a build with Seeed's options; 0x2004c000 is the bound used here.
NOTE_RAM = {
    "cv1": (0x2006F000, 0x1000, 0x2006F000),
    "clip": (0x2006D000, 0x1000, 0x2004C000),
}


def note_ram(board: str, base: Path, parts: dict) -> list[str]:
    """The note sits in the reserved area, the area is outside the application's RAM, the PCD area and the loader's RAM, and nothing else of the image is in it."""
    from elftools.elf.elffile import ELFFile

    addr, size, loader_end = NOTE_RAM[board]
    end = addr + size
    bad: list[str] = []
    area = parts.get("sram_retained_mem")
    if area is None or (area["address"], area["size"]) != (addr, size):
        bad.append(f"partition sram_retained_mem: {area}, the crash note area is 0x{addr:x} size 0x{size:x}")
    if addr < loader_end:
        bad.append(f"the crash note area 0x{addr:x} is inside the RAM of the stock loader (up to 0x{loader_end:x})")
    for name in ("sram_primary", "pcd_sram", "rpmsg_nrf53_sram"):
        p = parts.get(name)
        if p is not None and p["address"] < end and addr < p["address"] + p["size"]:
            bad.append(f"the crash note area overlaps {name} (0x{p['address']:x} size 0x{p['size']:x})")
    elf = base / "app" / "zephyr" / "zephyr.elf"
    if not elf.exists():
        return bad + [f"{elf}: missing"]
    with elf.open("rb") as f:
        e = ELFFile(f)
        inside = [(s.name, s["sh_addr"], s["sh_size"]) for s in e.iter_sections() if s["sh_flags"] & 2 and s["sh_size"] and s["sh_addr"] < end and addr < s["sh_addr"] + s["sh_size"]]
        syms = {}
        for sec in e.iter_sections():
            if sec.header["sh_type"] == "SHT_SYMTAB":
                for s in sec.iter_symbols():
                    if s.name in ("crash_ram", "retained_ram") and s["st_info"]["type"] == "STT_OBJECT" and s["st_shndx"] != "SHN_UNDEF":
                        syms.setdefault(s.name, []).append(s["st_value"])
    names = {n for n, _, _ in inside}
    if len(names) != 1:
        bad.append(f"sections of the image in the crash note area: {sorted(names) or 'none'}, expected the one section of the note")
    for name in ("crash_ram", "retained_ram"):
        at = [a for a in syms.get(name, []) if addr <= a < end]
        if not at:
            bad.append(f"{name} is at {[hex(a) for a in syms.get(name, [])]}, not in the crash note area 0x{addr:x} to 0x{end:x}")
    return bad


# The public key that both stock bootloaders embed: SHA-256 of the DER RSAPublicKey of MCUboot's root-rsa-2048.pem
SAMPLE_KEY_SHA256 = "fc5701dc6135e1323847bdc40f04d2e5bee5833b23c29f93593d00018cfa9994"
TLV_SHA256, TLV_KEYHASH, TLV_RSA2048_PSS = 0x10, 0x01, 0x20
MAGIC = 0x96F3B83D


def tlv_types(data: bytes) -> list[int]:
    hdr, size = struct.unpack("<H", data[8:10])[0], struct.unpack("<I", data[12:16])[0]
    off = hdr + size
    types = []
    while off + 4 <= len(data):
        magic, total = struct.unpack("<HH", data[off : off + 4])
        if magic not in (0x6907, 0x6908):
            break
        pos = off + 4
        while pos + 4 <= off + total:
            t, ln = struct.unpack("<BxH", data[pos : pos + 4])
            types.append(t)
            pos += 4 + ln
        off += total
    return types


def check(board: str, base: Path) -> list[str]:
    bad: list[str] = []
    cfg_path = base / "app" / "zephyr" / ".config"
    cfg = cfg_path.read_text() if cfg_path.exists() else ""
    if not cfg:
        return [f"{cfg_path}: missing"]

    # 1. the partition map
    pm = base / "partitions.yml"
    if not pm.exists():
        bad.append(f"{pm}: missing")
    else:
        parts = yaml.safe_load(pm.read_text())
        for name, (addr, size) in STOCK[board].items():
            p = parts.get(name)
            if p is None:
                bad.append(f"partition {name}: missing (stock: 0x{addr:x} size 0x{size:x})")
            elif (p["address"], p["size"]) != (addr, size):
                bad.append(f"partition {name}: 0x{p['address']:x} size 0x{p['size']:x}, the stock bootloader expects 0x{addr:x} size 0x{size:x}")
        bad.extend(note_ram(board, base, parts))

    # 2. overwrite only, the sample key, no counter
    if "CONFIG_MCUBOOT_IMGTOOL_OVERWRITE_ONLY=y" not in cfg.splitlines():
        bad.append("the application is not signed for overwrite only (CONFIG_MCUBOOT_IMGTOOL_OVERWRITE_ONLY=y missing): the stock bootloader does not swap")
    for line in cfg.splitlines():
        if line.startswith("CONFIG_MCUBOOT_SIGNATURE_KEY_FILE="):
            key = Path(line.split("=", 1)[1].strip('"'))
            if key.name != "root-rsa-2048.pem":
                bad.append(f"the signing key is {key.name}: a stock bootloader trusts root-rsa-2048.pem only")
            elif key.exists():
                der = subprocess.run(["openssl", "rsa", "-in", str(key), "-RSAPublicKey_out", "-outform", "DER"], capture_output=True).stdout
                if hashlib.sha256(der).hexdigest() != SAMPLE_KEY_SHA256:
                    bad.append(f"{key} is not the public sample key (key hash differs from {SAMPLE_KEY_SHA256})")
            break
    else:
        bad.append("CONFIG_MCUBOOT_SIGNATURE_KEY_FILE is not set")
    for line in cfg.splitlines():
        if line.startswith("CONFIG_MCUBOOT_HW_DOWNGRADE_PREVENTION=y") or line.startswith("CONFIG_MCUBOOT_HARDWARE_DOWNGRADE_PREVENTION=y"):
            bad.append("a hardware downgrade counter in the image: the stock bootloader has none")

    # 3. no bootloader
    for p in (base / "mcuboot").rglob("zephyr.elf") if (base / "mcuboot").exists() else []:
        bad.append(f"{p}: a bootloader was built")
    for name in ("merged.hex", "merged_CPUNET.hex", "mcuboot_primary.hex", "net_provision.hex", "b0n_container.hex"):
        if (base / name).exists():
            bad.append(f"{base / name}: a build keeps no bootloader or merged hex file")
    if list((base / "b0n").rglob("zephyr.elf")) if (base / "b0n").exists() else []:
        bad.append("the network core bootloader (b0n) was built")

    # 4. the images
    want = next((l.split("=", 1)[1].strip('"') for l in cfg.splitlines() if l.startswith("CONFIG_MF_FW_VERSION=")), None)
    for rel in ("app/zephyr/zephyr.signed.bin", "signed_by_mcuboot_and_b0_ipc_radio.bin"):
        f = base / rel
        if not f.exists():
            bad.append(f"{f}: missing")
            continue
        d = f.read_bytes()
        magic, _load, hdr, prot, size, _flags, major, minor, rev, _build = struct.unpack("<IIHHIIBBHI", d[:28])
        if magic != MAGIC or hdr != 0x200 or prot != 0:
            bad.append(f"{rel}: header magic/size/protected TLV is not what the stock bootloader reads (0x200, none)")
        if want and f"{major}.{minor}.{rev}" != want:
            bad.append(f"{rel}: version {major}.{minor}.{rev}, the firmware says {want}")
        if sorted(tlv_types(d)) != sorted([TLV_SHA256, TLV_KEYHASH, TLV_RSA2048_PSS]):
            bad.append(f"{rel}: TLVs {[hex(t) for t in tlv_types(d)]}, expected a hash, a key hash and one RSA-2048 PSS signature")
    return bad


def main() -> int:
    if len(sys.argv) != 3 or sys.argv[1] not in STOCK:
        print("usage: check_stock_layout.py <cv1|clip> <build folder>", file=sys.stderr)
        return 2
    bad = check(sys.argv[1], Path(sys.argv[2]))
    for b in bad:
        print(f"  {b}")
    if not bad:
        print(f"  stock layout ok: {sys.argv[1]} matches the bootloader it ships with, no bootloader in the build")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())

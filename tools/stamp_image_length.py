#!/usr/bin/env python3
"""Writes the size of an ESP32-S3 zephyr.bin into the length tag of the image (core/mf_update.h, ports/zephyr/mf_image_tag.c).

  stamp_image_length.py <zephyr.bin>            stamp the file in place (the build runs this after the last step that writes the file)
  stamp_image_length.py --check <zephyr.bin>    only check: exit 0 when the tag holds the size of the file, 1 when not, 2 for a bad file

The tag is 16 bytes: the magic MFIMGLEN, the length (little endian), the length inverted. The firmware hashes the flash from offset 0 for `length` bytes; the server hashes
the whole uploaded file (texzel_server/firmware.py: hashlib.sha256 of the bytes), so the two are the same bytes when `length` is the size of the file. The step changes the
8 bytes of the two numbers and nothing else, so the size does not move. It finds the tag by its magic and refuses a file that holds the magic not exactly once.
Run it again on a stamped file and nothing changes. It reads and writes only the file named.
"""
import struct
import sys

MAGIC = b"MFIMGLEN"
TAG_LEN = 16
MIN_LENGTH = 4096          # the same as MF_IMAGE_TAG_MIN_LENGTH


class StampError(Exception):
    pass


def esp_image_end(data: bytes) -> int:
    """The end of the ESP image at the start of the file (header, segments, padding to 16 bytes, one checksum byte), or 0 when the file does not start with one.
    esptool checksums the segments (the ROM checks the sum when it loads the file), so the tag must not be inside them."""
    if len(data) < 24 or data[0] != 0xE9:
        return 0
    off = 24
    for _ in range(data[1]):
        if off + 8 > len(data):
            return 0
        off += 8 + struct.unpack_from("<I", data, off + 4)[0]
    return (off | 15) + 1


def find_tag(data: bytes) -> int:
    first = data.find(MAGIC)
    if first < 0:
        raise StampError("no length tag in the file (the image was not built with ports/zephyr/mf_image_tag.c)")
    if data.find(MAGIC, first + 1) >= 0:
        raise StampError("the length tag magic is in the file more than once")
    if first + TAG_LEN > len(data):
        raise StampError("the length tag runs past the end of the file")
    if first < esp_image_end(data):
        raise StampError("the length tag is inside a checksummed segment of the ESP image (offset %d): it must be in read only data that stays in flash" % first)
    return first


def stamped_length(data: bytes) -> int | None:
    """The length the tag holds, or None when it is not stamped."""
    at = find_tag(data)
    length, inv = struct.unpack_from("<II", data, at + len(MAGIC))
    return length if length == (~inv) & 0xFFFFFFFF else None


def stamp(data: bytes) -> bytes:
    """The same bytes with the tag holding len(data)."""
    if len(data) < MIN_LENGTH:
        raise StampError("the file is smaller than %d bytes" % MIN_LENGTH)
    at = find_tag(data)
    out = bytearray(data)
    struct.pack_into("<II", out, at + len(MAGIC), len(data), (~len(data)) & 0xFFFFFFFF)
    return bytes(out)


def main(argv: list[str]) -> int:
    check = argv[:1] == ["--check"]
    args = argv[1:] if check else argv
    if len(args) != 1:
        print(__doc__, file=sys.stderr)
        return 2
    path = args[0]
    try:
        with open(path, "rb") as f:
            data = f.read()
        if check:
            return 0 if stamped_length(data) == len(data) else 1
        out = stamp(data)
        if out != data:
            with open(path, "wb") as f:
                f.write(out)
        print("stamped %s: length %d" % (path, len(out)))
        return 0
    except (StampError, OSError) as e:
        print("stamp_image_length: %s" % e, file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

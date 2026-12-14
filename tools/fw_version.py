#!/usr/bin/env python3
"""The version of a firmware release and the build number in its image header (docs/update-tests.md, RELEASING.md).

A release is `X.Y.Z` (stable) or `X.Y.Z-beta.N` (beta). The MCUboot image header holds the version `X.Y.Z` and a build number next to it, which imgtool writes from
`--version X.Y.Z+B`. The build number is what lets a beta and a stable release with the same X.Y.Z be two different images on the server:

    stable  X.Y.Z          image version X.Y.Z+0   (also what an image built with no MF_RELEASE says: imgtool's default build number is 0)
    beta    X.Y.Z-beta.N   image version X.Y.Z+N   (N is 1 or more, so a beta never has the build number of the stable release)

The recorder compares only X.Y.Z (capability record, update gate, floor), so the build number changes nothing on the recorder. The server keeps an image under (board,
version, build) and checks that the header says the build number of the release in the signed list (texzel_server/fwfeed.py, `build_of`).

    tools/fw_version.py imgtool <release>     prints X.Y.Z+B
    tools/fw_version.py app <release>         prints the Kconfig lines of the application image (CONFIG_MF_FW_VERSION and CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION)
    tools/fw_version.py sysbuild <release>    prints the sysbuild line that signs the network core image of the CV1 and the Clip with the same version
    tools/mfb sets these for a build made with MF_RELEASE=<release>
"""

import re
import sys

RELEASE = re.compile(r"^(\d+)\.(\d+)\.(\d+)(?:-beta\.(\d+))?$")
MAX_BUILD = 0xFFFFFFFF  # the build number of an MCUboot header is 32 bits


def parse(release: str) -> tuple[str, int]:
    """(`X.Y.Z`, build number) of a release. Raises ValueError for any other form, and for `-beta.0` (that build number belongs to the stable release)."""
    m = RELEASE.match(release.strip())
    if m is None:
        raise ValueError(f"{release!r} is not X.Y.Z or X.Y.Z-beta.N")
    build = 0 if m.group(4) is None else int(m.group(4))
    if m.group(4) is not None and not 1 <= build <= MAX_BUILD:
        raise ValueError(f"the beta number of {release!r} must be 1 or more")
    return ".".join(m.group(i) for i in (1, 2, 3)), build


def imgtool_version(release: str) -> str:
    """The `--version` that imgtool gets: `X.Y.Z+B`."""
    version, build = parse(release)
    return f"{version}+{build}"


def app_conf(release: str) -> str:
    version, _ = parse(release)
    return f'CONFIG_MF_FW_VERSION="{version}"\nCONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION="{imgtool_version(release)}"\n'


def sysbuild_conf(release: str) -> str:
    return f'SB_CONFIG_SECURE_BOOT_MCUBOOT_VERSION="{imgtool_version(release)}"\n'


def main(argv: list[str]) -> int:
    modes = {"imgtool": lambda r: imgtool_version(r) + "\n", "app": app_conf, "sysbuild": sysbuild_conf}
    if len(argv) != 3 or argv[1] not in modes:
        print(__doc__, file=sys.stderr)
        return 2
    try:
        sys.stdout.write(modes[argv[1]](argv[2]))
    except ValueError as e:
        print(f"fw_version: {e}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))

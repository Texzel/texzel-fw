"""The CMD12 fix of Zephyr's sdhc_spi (patches/zephyr/0001). native_sim has no SD card driver, so this checks what a computer can:
the two copies of the patch are equal, the decoding function in the patch is compiled and run on the bytes captured from a CV1's card,
and the patched driver is the one in the workspace. What only the board shows is a multiple block read.
"""
import os
import re
import subprocess
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
PATCH = os.path.join(ROOT, "patches", "zephyr", "0001-sdhc-spi-cmd12-shifted-reply.patch")
PATCH_ESP = os.path.join(ROOT, "patches", "zephyr_esp", "0001-sdhc-spi-cmd12-shifted-reply.patch")
OUT = os.path.join(os.environ.get("MF_OUT", os.path.expanduser("~/.cache/mf-build")), "test-sdhc-cmd12")


def added_lines(path):
    with open(path) as f:
        return [line[1:] for line in f.read().splitlines(keepends=True) if line.startswith("+") and not line.startswith("+++")]


class Cmd12(unittest.TestCase):
    def test_both_workspaces_get_the_same_patch(self):
        with open(PATCH) as a, open(PATCH_ESP) as b:
            self.assertEqual(a.read(), b.read())

    def test_decoder_reads_a_reply_that_starts_inside_a_byte(self):
        text = "".join(added_lines(PATCH))
        m = re.search(r"static uint8_t sdhc_spi_unshift_r1\(.*?\n\}\n", text, re.S)
        self.assertIsNotNone(m, "the patch has no sdhc_spi_unshift_r1")
        os.makedirs(OUT, exist_ok=True)
        src = os.path.join(OUT, "unshift.c")
        exe = os.path.join(OUT, "unshift")
        with open(src, "w") as f:
            f.write("#include <stdint.h>\n#include <stdio.h>\n#include <stdlib.h>\n")
            f.write(m.group(0))
            f.write("int main(int argc, char **argv)\n{\n    if (argc < 3) {\n        return 1;\n    }\n"
                    "    printf(\"%02x\\n\", sdhc_spi_unshift_r1((uint8_t)strtoul(argv[1], 0, 16), (uint8_t)strtoul(argv[2], 0, 16)));\n"
                    "    return 0;\n}\n")
        subprocess.run(["cc", "-Wall", "-Wextra", "-Werror", "-o", exe, src], check=True)

        def decode(first, second):
            return subprocess.run([exe, "%02x" % first, "%02x" % second], check=True, capture_output=True, text=True).stdout.strip()

        # the pendant's capture "ff fe 42 49 4d 4f 01 3f e0 1f ff": the reply starts after three one bits, in 0xe0, and 0x1f follows.
        # The old parser skipped 0xe0 (top bit set) and read 0x1f, which is ILLEGAL_COMMAND with the idle bit, as R1.
        self.assertEqual(decode(0xE0, 0x1F), "00")
        self.assertEqual(decode(0xF8, 0x00), "00")       # five ones, then R1 = 0
        self.assertEqual(decode(0xFE, 0x80), "40")       # seven ones, then R1 = 0100 0000
        self.assertEqual(decode(0xFC, 0x20), "08")       # six ones, then R1 = 0000 1000 (the 0, the rest of 0xfc, and the start of 0x20)
        self.assertEqual(decode(0x80, 0x3F), "00")       # one one, then 0 000 0000 and the next byte's first bit
        # an aligned reply (top bit clear) never reaches the decoder; its path is the stock one

    def test_the_workspace_driver_has_the_fix(self):
        driver = os.path.join(os.path.expanduser(os.environ.get("MF_WS", "~/ncs/mf-ws335")), "zephyr", "drivers", "sdhc", "sdhc_spi.c")
        if not os.path.exists(driver):
            self.skipTest("no workspace")
        with open(driver) as f:
            text = f.read()
        self.assertIn("sdhc_spi_unshift_r1", text)
        self.assertIn("SD_STOP_TRANSMISSION", text)


if __name__ == "__main__":
    unittest.main()

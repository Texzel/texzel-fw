"""CVE-2026-18747 (GHSA-g6cx-xj75-hvfw). The MCUmgr serial transport must refuse a frame that declares a packet length of 2 bytes or less
(patches/zephyr/0005, zephyr commit f7fc3e77). This checks what a computer can: the patch is in the manifest, the workspace file has the check, and
the function from the workspace file, compiled on the host with small stubs, refuses the 7 byte frame of the advisory and still takes a real one.
The same function runs on the board in the CV1 and Clip images (USB CDC, inside a signed update window)."""
import os
import re
import subprocess
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
PATCH = os.path.join(ROOT, "patches", "zephyr", "0005-mcumgr-serial-minimum-receive-size.patch")
MANIFEST = os.path.join(ROOT, "patches", "zephyr", "manifest")
OUT = os.path.join(os.environ.get("MF_OUT", os.path.expanduser("~/.cache/mf-build")), "test-mcumgr-serial")
SOURCE = os.path.join(os.path.expanduser(os.environ.get("MF_WS", "~/ncs/mf-ws335")), "zephyr", "subsys", "mgmt", "mcumgr", "transport", "src", "serial_util.c")

HARNESS = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
struct net_buf { uint8_t *data; uint16_t len; };
struct mcumgr_serial_rx_ctxt { struct net_buf *nb; uint16_t pkt_len; };
static uint16_t net_buf_pull_be16(struct net_buf *b)
{
    uint16_t v = (uint16_t)((b->data[0] << 8) | b->data[1]);
    b->data += 2;
    b->len -= 2;
    return v;
}
%s
int main(int argc, char **argv)
{
    /* argv[1] is the declared length, argv[2] the number of bytes in the buffer */
    uint8_t raw[8] = {(uint8_t)(strtoul(argv[1], 0, 10) >> 8), (uint8_t)strtoul(argv[1], 0, 10), 1, 2, 3, 4, 5, 6};
    struct net_buf nb = {raw, (uint16_t)strtoul(argv[2], 0, 10)};
    struct mcumgr_serial_rx_ctxt rx = {&nb, 0};
    int rc = mcumgr_serial_extract_len(&rx);
    printf("%%d %%u\n", rc, rx.pkt_len);
    return 0;
}
"""


def extract(text):
    m = re.search(r"static int mcumgr_serial_extract_len\(.*?\n\}\n", text, re.S)
    return m.group(0) if m else None


class McumgrSerial(unittest.TestCase):
    def test_the_patch_is_in_the_manifest_and_adds_the_check(self):
        with open(MANIFEST) as f:
            self.assertIn("0005-mcumgr-serial-minimum-receive-size.patch|subsys/mgmt/mcumgr/transport/src/serial_util.c|", f.read())
        with open(PATCH) as f:
            added = [line for line in f.read().splitlines() if line.startswith("+") and not line.startswith("+++")]
        self.assertTrue(any("pkt_len <= sizeof(uint16_t)" in line for line in added))

    def test_the_workspace_file_has_the_fix(self):
        if not os.path.exists(SOURCE):
            self.skipTest("no workspace")
        with open(SOURCE) as f:
            body = extract(f.read())
        self.assertIsNotNone(body, "mcumgr_serial_extract_len not found in serial_util.c")
        self.assertRegex(body, r"pkt_len\s*<=\s*sizeof\(uint16_t\)", "CVE-2026-18747 fix is missing: run tools/apply_zephyr_patches")

    def test_the_function_refuses_a_length_of_two_or_less_and_takes_a_real_one(self):
        if not os.path.exists(SOURCE):
            self.skipTest("no workspace")
        with open(SOURCE) as f:
            body = extract(f.read())
        os.makedirs(OUT, exist_ok=True)
        src, exe = os.path.join(OUT, "extract_len.c"), os.path.join(OUT, "extract_len")
        with open(src, "w") as f:
            f.write(HARNESS % body)
        subprocess.run(["cc", "-Wall", "-Werror", "-o", exe, src], check=True)

        def call(declared, behind):
            return subprocess.run([exe, str(declared), str(behind)], check=True, capture_output=True, text=True).stdout.split()

        einval = str(-22)
        self.assertEqual(call(0, 7)[0], einval)      # the 7 byte frame of the advisory: length 0
        self.assertEqual(call(1, 7)[0], einval)      # length 1
        self.assertEqual(call(2, 7)[0], einval)      # length 2 is the CRC alone, no data
        self.assertEqual(call(3, 7), ["0", "3"])      # one byte of data and the CRC
        self.assertEqual(call(100, 7), ["0", "100"])
        self.assertEqual(call(5, 1)[0], einval)      # fewer than 2 bytes in the buffer: refused before the read


if __name__ == "__main__":
    unittest.main()

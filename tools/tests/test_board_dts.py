"""Checks on the devicetree and Kconfig that a board build produced (run by `tools/mfverify images`, after the images are built).

These are the board facts that native_sim cannot show. Each one names the board fact it checks.
A failure prints the pattern and the image only, never the whole devicetree.
"""
import os
import re
import unittest

OUT = os.environ.get("MF_OUT", os.path.expanduser("~/.cache/mf-build"))


def read(image, name, sub=("app", "zephyr")):
    path = os.path.join(OUT, image, *sub, name)
    if not os.path.exists(path):
        raise unittest.SkipTest("%s is not built (tools/mfb %s)" % (path, image))
    with open(path) as f:
        return f.read()


class Base(unittest.TestCase):
    def has(self, pattern, text, image, flags=0):
        self.assertTrue(re.search(pattern, text, flags), "%s: no match for %s" % (image, pattern))

    def lacks(self, pattern, text, image):
        self.assertIsNone(re.search(pattern, text), "%s: unexpected match for %s" % (image, pattern))


class XiaoSense(Base):
    images = ("dk2", "dk1")

    def test_s1_microphone_rail_is_named_and_switched(self):
        for image in self.images:
            dts = read(image, "zephyr.dts")
            cfg = read(image, ".config")
            self.has(r"mic_rail: msm261d3526hicpm-c-en \{", dts, image)
            self.has(r"mic-supply = < &mic_rail >;", dts, image)
            self.has(r"CONFIG_REGULATOR=y", cfg, image)
            self.has(r"CONFIG_REGULATOR_FIXED=y", cfg, image)

    def test_s2_p0_14_is_held_low(self):
        for image in self.images:
            dts = read(image, "zephyr.dts")
            m = re.search(r"read_bat \{(.*?)\};", dts, re.S)
            self.assertIsNotNone(m, image)
            self.has(r"gpio-hog;", m.group(1), image)
            self.has(r"output-low;", m.group(1), image)
            self.has(r"gpios = < 0xe 0x0 >", m.group(1), image)        # pin 14, active high: low is physically low
            self.lacks(r"battery-enable-gpios", dts, image)            # the code must never drive P0.14 high again

    def test_s3_unused_flash_is_suspended(self):
        for image in self.images:
            self.has(r"CONFIG_PM_DEVICE=y", read(image, ".config"), image)

    def test_s4_the_charge_pin_is_never_driven_high(self):
        for image in self.images:
            dts = read(image, "zephyr.dts")
            m = re.search(r"charge_current \{(.*?)\};", dts, re.S)
            if m is None:
                continue                                                # the default: an input, 50 mA
            self.has(r"gpios = < 0xd 0x0 >", m.group(1), image)        # MF_CHARGE=100: pin 13, low is physically low
            self.has(r"output-low;", m.group(1), image)
            self.lacks(r"output-high;", m.group(1), image)

    def test_s5_charge_status_has_a_pull_up(self):
        for image in self.images:
            self.has(r"charging-gpios = < &gpio0 0x11 0x11 >;", read(image, "zephyr.dts"), image)   # active low (1) with pull up (0x10)


class PowerOff(Base):
    def test_o5_o7_the_nordic_boards_can_power_off_and_the_wake_is_the_button(self):
        for image in ("dk2", "dk1", "cv1"):
            self.has(r"CONFIG_POWEROFF=y", read(image, ".config"), image)
            self.has(r"button-gpios = <", read(image, "zephyr.dts"), image)


class QuietSerial(Base):
    """A serial port that is on keeps the high speed clock running: about 570 uA, measured by Seeed on the Clip."""

    def test_no_console_on_the_wires_and_no_log(self):
        for image in ("cv1", "clip", "dk2", "dk1"):
            cfg = read(image, ".config")
            self.lacks(r"(?m)^CONFIG_(UART_CONSOLE|LOG|UART_NRFX)=y", cfg, image)
        for image in ("cv1", "clip"):
            m = re.search(r"uart0: uart@8000 \{(.*?)\};", read(image, "zephyr.dts"), re.S)
            self.assertIsNotNone(m, image)
            self.has(r'status = "disabled"', m.group(1), image)


class Microphone(Base):
    def test_every_nordic_board_sets_the_gain_of_its_maker(self):
        for image, gain in (("cv1", "0x3c"), ("dk2", "0x40"), ("dk1", "0x40"), ("clip", "0x48")):
            self.has(r"mic-gain = < %s >" % gain, read(image, "zephyr.dts"), image)

    def test_the_cv1_drives_the_power_pin_and_the_sleep_is_off(self):
        self.has(r"pdm-enable-gpios = < &gpio1 0x4 ", read("cv1", "zephyr.dts"), "cv1")
        self.lacks(r"(?m)^CONFIG_MF_MIC_SLEEP=y", read("cv1", ".config"), "cv1")


class Cv1(Base):
    def test_the_charger_signal_is_active_low_with_a_pull_up(self):
        self.has(r"charging-gpios = < &gpio0 0x7 0x11 >", read("cv1", "zephyr.dts"), "cv1")     # 0x10 pull up, 0x01 active low

    def test_the_battery_divider_is_the_one_on_the_parts_list(self):
        self.has(r"battery-divider = < 0x5db 0x1f3 >", read("cv1", "zephyr.dts"), "cv1")        # 1499 / 499

    def test_the_antenna_switch_is_named_for_the_port(self):
        self.has(r"antenna-enable-gpios = < &gpio1 0x3 ", read("cv1", "zephyr.dts"), "cv1")

    def partitions(self):
        path = os.path.join(OUT, "cv1", "partitions.yml")
        if not os.path.exists(path):
            raise unittest.SkipTest("cv1 is not built")
        with open(path) as f:
            return f.read()

    def test_o3_the_end_of_the_flash_is_the_pinned_layout(self):
        text = self.partitions()
        self.has(r"^app:\n  address: 0x10200\n  end_address: 0xf6000\n", text, "cv1", re.M)
        self.has(r"^littlefs_storage:\n  address: 0xf6000\n  end_address: 0xfc000\n", text, "cv1", re.M)
        self.has(r"^settings_storage:\n  address: 0xfc000\n  end_address: 0xfe000\n", text, "cv1", re.M)
        self.has(r"^EMPTY_0:\n  address: 0xfe000\n  end_address: 0x100000\n", text, "cv1", re.M)


if __name__ == "__main__":
    unittest.main()

"""Writes the motion traces the host tests replay (core/mf_motion.h): accelerometer samples at 26 Hz, in milli g, one row per sample
(t_ms,x_mg,y_mg,z_mg).

THESE ARE SYNTHETIC. No recording of a worn Omi or Clip exists yet: the traces are built to the shapes the detector must tell apart (a
still board with sensor noise, walking, being picked up from a desk, a single knock, a slow tilt). The test code reads any file of this
format, so a recording from a real device (the logging build, boards/xiao_sense/README.md "Motion sensor, waiting on hardware") can be
saved next to these and replayed by adding one line to tests/test_motion.c.

Run:  python3 -I make_motion_fixtures.py [output directory, default: this one]
"""
import math
import os
import sys

RATE_HZ = 26
DT_MS = 1000 // RATE_HZ + (1 if 1000 % RATE_HZ else 0)   # 39 ms, the 26 Hz period of the sensor rounded
NOISE_MG = 8.0


class Lcg:
    def __init__(self, seed):
        self.s = seed

    def gauss(self):
        total = 0.0
        for _ in range(12):
            self.s = (self.s * 1664525 + 1013904223) & 0xFFFFFFFF
            total += self.s / 4294967296.0
        return total - 6.0


def trace(seconds, fn, seed):
    rng = Lcg(seed)
    rows = []
    n = int(seconds * 1000 / DT_MS)
    for i in range(n):
        t = i * DT_MS
        x, y, z = fn(t / 1000.0)
        rows.append((t, round(x + NOISE_MG * rng.gauss()), round(y + NOISE_MG * rng.gauss()), round(z + NOISE_MG * rng.gauss())))
    return rows


def still(t):
    return 0.0, 0.0, 1000.0


def walking(t):
    # steps at 1.8 Hz: a vertical bounce of about 350 mg peak and a sway of 150 mg
    w = 2 * math.pi * 1.8 * t
    return 150 * math.sin(w / 2), 100 * math.sin(w / 2 + 1.0), 1000 + 350 * math.sin(w)


def tilt_pickup(t):
    # still for 4 s, then 1 s of lifting and tilting (gravity swings from z to x, with a jerk), then held still in the new attitude
    if t < 4.0:
        return 0.0, 0.0, 1000.0
    if t < 5.0:
        k = (t - 4.0)
        a = k * math.pi / 3
        jerk = 500 * math.sin(k * math.pi * 3) * math.exp(-k)
        return 1000 * math.sin(a) + jerk, 150 * math.sin(k * 7), 1000 * math.cos(a) + jerk
    a = math.pi / 3
    return 1000 * math.sin(a), 0.0, 1000 * math.cos(a)


def knock(t):
    # a single 40 ms knock of 900 mg on a still board at 2 s
    if 2.0 <= t < 2.04:
        return 700.0, 300.0, 1000 + 900.0
    return 0.0, 0.0, 1000.0


def slow_tilt(t):
    # a board slowly tilted over 20 s (a sleeper turning over): gravity moves at 3 degrees a second, no jerk
    a = math.radians(3.0 * t)
    return 1000 * math.sin(a), 0.0, 1000 * math.cos(a)


def stitched(parts):
    rows = []
    t0 = 0
    for part in parts:
        for t, x, y, z in part:
            rows.append((t0 + t, x, y, z))
        t0 = rows[-1][0] + DT_MS
    return rows


def write(path, rows):
    with open(path, "w") as f:
        f.write("t_ms,x_mg,y_mg,z_mg\n")
        for r in rows:
            f.write("%d,%d,%d,%d\n" % r)


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.abspath(__file__))
    write(os.path.join(out, "still.csv"), trace(60, still, 1))
    # 15 s still, 20 s walking, 25 s still: the detector must start once during the walk and stop a few seconds after it
    write(os.path.join(out, "walk.csv"), stitched([trace(15, still, 2), trace(20, walking, 3), trace(25, still, 4)]))
    write(os.path.join(out, "pickup.csv"), trace(30, tilt_pickup, 5))
    write(os.path.join(out, "knock.csv"), trace(10, knock, 7))
    write(os.path.join(out, "slow_tilt.csv"), trace(30, slow_tilt, 8))


if __name__ == "__main__":
    main()

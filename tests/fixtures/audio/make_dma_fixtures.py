#!/usr/bin/env python3
"""Makes the DMA buffer recordings of tests/zephyr/dmic from the shared speech recording (jfk_16k.raw, 16 kHz mono 16 bit).

These are NOT captures from a board (no hardware yet, see boards/esp32s3_i2s/README.md). They are what the ESP32-S3 I2S receiver's DMA
buffer holds for each microphone type, built by hand from the documented formats:

  jfk_dma_pdm_16k.raw      PDM microphone: the receiver's hardware filter delivers 16 bit little endian samples, one slot read.
  jfk_dma_i2s_16k_32.raw   I2S microphone (24 bit data, 32 bit slots): one 32 bit little endian word per sample, the 24 bit sample
                           left justified (bits 31..8), the low 8 bits of the word zero as the microphone sends them after its data.
                           The 24 bit sample is the 16 bit one with 8 bits of low level detail added below it, so the top 16 bits
                           of every word are the original sample exactly.

Run:  python3 make_dma_fixtures.py [seconds]      (default 5; the files are written next to this script)
"""
import pathlib
import struct
import sys

here = pathlib.Path(__file__).resolve().parent
seconds = float(sys.argv[1]) if len(sys.argv) > 1 else 5.0
raw = (here / "jfk_16k.raw").read_bytes()
count = min(len(raw) // 2, int(seconds * 16000))
samples = struct.unpack("<%dh" % count, raw[: count * 2])

(here / "jfk_dma_pdm_16k.raw").write_bytes(struct.pack("<%dh" % count, *samples))

words = []
for i, s in enumerate(samples):
    detail = (i * 37 + s * 11) & 0xFF          # deterministic stand in for the microphone's 8 lowest bits
    words.append(((s << 16) | (detail << 8)) & 0xFFFFFFFF)
(here / "jfk_dma_i2s_16k_32.raw").write_bytes(struct.pack("<%dI" % count, *words))
print("%d samples (%.2f s)" % (count, count / 16000.0))

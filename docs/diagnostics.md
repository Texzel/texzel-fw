# Field diagnostics: formats and rules

This is the contract between the firmware (the benchmark image and the logging mode), the web page in `web/bench/` and the tools in
`tools/fielddiag/`. A tester guide is in `docs/tester-guide.md`.

## What leaves the device

Statistics only. The benchmark measures the microphone on the chip and sends numbers, never samples. The logging mode sends counters
and levels per minute. Audio clips exist only when the tester switched them on for a run (`clips` true in the header, off by default),
and the bundle tool drops them unless it is told to keep them. The device never sends its hardware id, a Bluetooth address, a relay id,
a name or a position. The only identity of a bundle is a random tester id made by the tool on the tester's computer.

## The dump (device to computer, over USB serial or Bluetooth)

Plain text. Lines that start with `# ` are progress messages for a human and are not part of the dump. The dump is:

    MFDIAG-BEGIN 1
    {...one JSON object per line...}
    MFDIAG-END crc=0123abcd lines=57

`crc` is CRC 32 IEEE (the zlib one), lowercase hex, 8 digits, over the bytes of every record line between the markers, each with its
`\n`. `lines` counts the record lines. Numbers may have decimals (the firmware prints at most three). A record has a `k` (kind).

### Header, first record, exactly one

    {"k":"hdr","fmt":1,"mode":"bench","fw":"texzel-bench-0.1.0","model":"Omi DK2","board":"xiao_sense","mcu":"nrf52840",
     "encoder":"opus","sim":false,"clips":false,"scale":100,"reset":"power","caps":{...}}

* `mode` is `bench` or `log`. `board` is the capability record's board name. `mcu` is the SoC (`nrf52840`, `nrf5340`, `esp32s3`,
  `native_sim`). `encoder` is `opus` or `stub` (the stand in encoder's timing is not Opus's, so tools keep it out of profiles).
* `sim` is true on native_sim: those numbers are a model, never mixed into a profile unless asked.
* `scale` is the percent of the normal phase durations (100 on a board; the simulator runs a short version).
* `reset` is the reset cause of this boot: `power`, `pin`, `watchdog`, `soft`, `brownout` or `other`.
* `caps` is the capability record of `core/mf_proto.h` without its `device_id`.

### Benchmark records

    {"k":"phase","name":"idle","ms":120000,"mv0":4012,"mv1":4009,"pct0":84,"pct1":84,"ma":null}
    {"k":"metric","name":"mic.noise_dbfs","u":"dBFS","v":-71.2,"n":750}
    {"k":"stat","name":"opus.encode_us","u":"us","n":500,"min":2900,"med":3100,"p95":3300,"max":4100,"mean":3120.5}
    {"k":"skip","name":"ble.throughput_kbps","why":"no central connected"}
    {"k":"note","text":"the reference tone was not heard"}
    {"k":"done","ms":905000,"phases":10,"skipped":3}

* Phases, in the order the image runs them: `quiet`, `tone`, `opus`, `card`, `wake`, `idle`, `adv`, `rec`, `conn`, `ble`. `mv0`, `pct0` are
  the battery at the start of the phase, `mv1`, `pct1` at the end (`null` when the board cannot sense it). `ma` is the mean current in
  milliamps when an INA219 is wired (`null` otherwise); tools can fill it from a PPK2 capture (`fielddiag ppk2`).
* Metric and stat names, units and ranges are in `tests/fixtures/fielddiag/metrics.tsv`, which the firmware table and the tools both
  check themselves against. `v`, `n`, and the stat fields are numbers. A metric the board could not measure is a `skip` with a reason,
  never a made up value. `done` is the last record: a dump without it is a run that was cut short.
* Samples lost on the way, required on every board: `mic.lost_samples` (16 kHz samples that never reached the application, over every
  time the microphone ran), `mic.gap_events` (how many gaps) and `mic.longest_gap_samples`; `n` is the blocks the driver delivered. The port counts
  them from the continuity of its 20 ms blocks (`core/mf_gap.h`); a board whose port cannot gives a `skip` for all three. Zero is the pass.

### Logging mode records

Every one has `b` (boot counter, from 1) and `t` (seconds since that boot).

    {"k":"boot","b":3,"t":0,"reset":"watchdog"}
    {"k":"min","b":3,"t":660,"mv":3987,"pct":81,"chg":0,"floor":-62.4,"frames":3000,"voiced":210,"trig":2,"hang":900,
     "rej_band":35,"rej_short":4,"stall_ms":38,"adv":"normal"}
    {"k":"conn","b":3,"t":700,"ev":"up"}
    {"k":"conn","b":3,"t":790,"ev":"down","dur_s":90}
    {"k":"xfer","b":3,"t":790,"bytes":524288,"ms":9100,"retries":12}
    {"k":"clip","b":3,"t":812,"why":"onset","fmt":"opus16","ms":2000,"b64":"..."}

* `min` is written once a minute: battery (`mv`, `pct`, `chg` 0 or 1), the detector's background level `floor` (dB below full scale),
  frames heard, frames the detector found voiced, recordings it started (`trig`), frames spent in the hangover (`hang`), frames that
  were loud enough but refused because the energy was not in the speech band (`rej_band`), bursts that never lasted long enough to start
  a recording (`rej_short`), the worst card stall of the minute in ms, and the advertising phase name.
  A board whose microphone can sleep (the Omi CV1, `boards/omi_cv1/README.md`) adds four keys after `adv`: `sleep_s` (whole seconds asleep
  in the minute), `wk_sp` (wakes on sound after which the detector heard speech), `wk_no` (wakes on sound after which it did not) and
  `wk_fast` (wakes that came at once, within a second of the hardware arming: sound while it armed, or a WAKE pin that does not go low).
  False wakes are `wk_no` plus `wk_fast`. `ms_off` is there only while sleep is switched off, and says why: `setup_failed`, `wake_failed` or
  `wake_stuck`. The first minute on a CV1 that keeps sleeping shows `sleep_s` near 60 and `wk_*` near 0 in a quiet room. Other boards have none of
  these keys. No change to the relay protocol: the dump format stays version 1, and a reader that ignores keys it does not know is not affected.
* `conn` has no address, only the event and, on `down`, how long the link lasted. `xfer` is one per link: segment bytes sent, the time
  they took and the notifications the radio stack refused and the application offered again.
* `clip` exists only when the header says `clips` true.

## The bundle (`.mfdiag`, made by the tools on the tester's computer)

JSON lines. First line the manifest, last line the trailer.

    {"k":"manifest","mfdiag":1,"kind":"bench","tester":"<32 random hex>","created":"23/11/2026","tool":"fielddiag 1","source":{<the header
     without its k, caps stripped of anything but the capability fields>},"opt":{"clips":false}}
    ...the dump's records, header removed, dropped fields removed...
    {"k":"trailer","lines":57,"crc32":"0123abcd"}

* `kind` is the header's `mode`. `created` is the date only. The trailer's crc covers the bytes of every line before it (manifest
  included), each with its `\n`; `lines` counts them.
* The bundle tool keeps only fields the schema names (`tools/fielddiag/schema.json`): anything else is dropped, `device_id` and any
  address shaped text are removed, and `clip` records are dropped unless `--keep-clips` is given and the header said `clips` true.
  The same rules are implemented in `web/bench/mfdiag.js`, and a test makes both produce the same bytes.

## Bluetooth service of the benchmark image

The benchmark image advertises as `texzel-bench` and serves one service on the family base `7a1fSSSS-6d72-4969-9c3e-5b2d8f4a1c07`
(`core/mf_gatt.h`), slots in the diagnostics range 0x0200 to 0x02ff, deliberately outside the relay's table:

| Slot | What | Properties |
| --- | --- | --- |
| 0x0201 | service | primary |
| 0x0202 | control | write, write without response. ASCII lines: `T <epoch_ms>` the phone's time, `C <connect_ms> <bytes> <ms>` what the phone measured of the link (its connect time, bytes received in the throughput test and how long), `R` send the results, `G` start the throughput test |
| 0x0203 | results | notify. The dump text in pieces of up to MTU minus 3 bytes |
| 0x0204 | stream | notify. Filler for the throughput test, 4 byte counter first |

The main image in logging mode serves the same service (same slots), so the same page exports its log (`R`), but only a tester's build has it: a release image carries no diagnostics service, and `MF_DIAG=1 tools/mfb <image>` adds it. Where it is built, every attribute needs the same authenticated key as the relay service, so the tester pairs the recorder first. In a release image the logging mode is still switched by holding the button for 2 seconds while the board starts.

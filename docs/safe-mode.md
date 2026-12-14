# Safe mode, the crash note and a start that goes on

The stock bootloaders of the CV1 and the Clip have no trial boot and no revert (`docs/stock-bootloaders.md`). A bad image of ours stays installed. Before this work a recorder that crashed at start restarted every 20 seconds for ever. Now it counts the crashes, leaves out the part that fails, and in the end keeps only what an owner needs to repair it from a phone.

Two things are built here.

1. Safe mode and the crash note.
2. A start that goes on when the microphone, the card or the encoder does not start. Bluetooth starts first, and the recorder says which part failed.

The decision rules are plain C with host tests in `core/mf_safe.c` and `tests/test_safe.c`. The wiring is in `app/src/mf_app.c`. The retained RAM and the fatal error handler are in `ports/zephyr/mf_wdt.c`.

## What counts as a crash

A crash is one of these:

* The hardware watchdog reset the chip.
* The core locked up (the chip says `lockup`).
* The fatal error handler wrote a note and restarted the chip (a fault, an assert, a stack overflow).
* A bootloader cleared the reset cause, but the note says that the next reset was a crash.
* A start did not finish and the chip gives no cause (see "A start that did not finish" below).

These are never a crash, whatever the RAM holds:

| What happened | Why it is not a crash |
| --- | --- |
| A power on, or a wake from the off state (the button, the charger) | The owner or the cable started it |
| A flat battery that the chip reports as `brownout` | The cell ran out. It is not the image's fault |
| The reset pin | A person pressed it |
| An update restart, or any other software restart without a note | The recorder or the bootloader asked for it |
| A stall of a loop that ended before the chip ran out | The supervisor takes its note and the stuck loops in the watchdog record back |

When the chip reports a power on, a wake, a brownout or the reset pin, that reset also starts the count again. A normal start always tries the whole recorder.

The nRF chips (DK1, DK2, CV1, Clip) give no cause bit for a power on, and none for a brownout. They report both as "no cause", and a bootloader in front of the image may clear the bits that they do give. So on these chips the count is not always cleared by a power on. It is cleared when the power was off long enough for the RAM to lose its content: then the note does not check out, and the start is fresh. A battery that is swapped in a moment, or a charger that returns at once, may keep the RAM and so the count. The ways out below do not depend on the cause.

## A start that did not finish

A hang in the start up, before the supervisor thread runs, writes no note, and the bootloader may have cleared the cause. The start therefore sets a mark in the note (`starting`) when it begins and clears it at the step `run`. A mark that is still set at the next start, with a cause of "none" or "other" from the chip, counts as a crash. Its stage is the step that the start had reached, so a hang in `mount` leads to a degraded start that leaves the mount out.

It is not counted when:

* the chip names a cause (power on, wake, brownout, pin, software restart), because then the chip says why it started;
* the cell reads below 3600 mV at the start (about 15 percent). A flat battery, or the owner switching off by pulling the cell, may have stopped the last start, and a recorder with a nearly empty cell must not go to safe mode for that;
* the owner's 10 second hold restarted the chip (the hold clears the mark).

A chip that cannot tell a hang from a power loss, and a board that cannot read the cell, count the hang. That is the safer choice, for these reasons. Safe mode keeps Bluetooth, the keys, the pairings and the update doors, so the owner can still repair the recorder from a phone, and it needs 3 such starts in a row (or 2 with a part that can be left out). Recordings are lost only while safe mode lasts. Every way out below still works, and the retry brings the whole recorder back after 30 quiet minutes. The other choice, to ignore a hang with no cause, leaves a bad image in a restart loop with no way out on the CV1 and the Clip.

## The ladder

`run` is the number of crashes in a row. Each crash adds one. The first start after the crash decides how much to start.

| Crashes in a row | The next start |
| --- | --- |
| 0 or 1 | Full start |
| 2 | Degraded start, if the part that failed last can be left out. Otherwise a full start |
| 3 or more | Safe mode |

There is a second count, for an image that crashes after the good start of 120 seconds (below), because each good start sets `run` back to 0 and 3 in a row never comes. `streak` counts every crash in a row. At 10 crashes in a row (`MF_SAFE_STREAK`) the next start is safe mode, whatever `run` says. The streak is set back to 0 by a whole start that runs for 30 minutes with the radio up (`MF_SAFE_LONG_MS`), a power on that the chip reports or that clears the RAM, the owner's 10 second hold, a retry, and a new image. A degraded or safe run does not clear it. An image that crashes every 130 seconds therefore reaches safe mode after about 10 times (130 + 20 to 32) seconds, which is about 25 minutes.

The part that failed last is the step of the start that the record had reached (`early`, `ble`, `storage`, `audio`, `encoder`, `keys`, `mount`, `rules`, `mic`, `run`).

| Step that failed last | A degraded start leaves out |
| --- | --- |
| `storage` | The card's port and its mount (a stand in with no card takes its place) |
| `mount` | The mount, and the card poll (the card is never read) |
| `audio`, `encoder`, `mic` | The microphone and the encoder |
| `ble`, `keys`, `rules`, `run`, `early` | Nothing. The keys are never left out |

## What safe mode keeps and leaves out

Kept: Bluetooth and the advertising schedule, the keys and the replay counters, the pairings (the bonds), signed commands, the pairing hold of 5 seconds, the update doors (Bluetooth and the cable) with the same version floor and the same checks, the battery guard, the update record, the watchdog, and a light signal (one short pulse every 30 seconds, and a long one when the hold of 10 seconds is used).

Left out: the microphone and the encoder (no sound), the card (never mounted, read, formatted or cleaned), the card poll, the log window on the card, and the recording rules in settings (the defaults are used).

Security is the same as in a normal start. The same code opens the keys, so an enrolled recorder takes only signed commands, with the same roles and the same replay counters. A pairing needs the same 5 second hold and one press. An update is checked by the stock bootloader against its signature. A signed `format_card` is refused in a start that leaves the card alone (the answer says so). A signed `capture` or `listen` is refused, because there is no sound to record. The reason is `busy`, which is the nearest word the protocol has.

Nothing is erased to recover: not a recording, not a key, not a pairing.

## A good start, and the ways out

A start is good after 120 seconds of running with the radio advertising. A good start sets `run` to 0. A whole start that runs for 30 minutes with the radio up is a long good run, and it sets `streak` to 0. Safe mode is never kept in flash. Only the count lives in RAM, so a recorder cannot be stuck in a state that it wrote itself.

Ways out of safe mode and of a degraded start:

1. **A power on.** Any power on, wake, brownout or reset pin that the chip reports starts a full start. On the nRF chips a power on gives no cause, so what clears the count is the loss of the RAM (see above). If the count survives a quick power cycle, use the button or wait for the retry.
2. **A good update.** A new image has a new id, and a new id starts a new count.
3. **The button.** Hold the button for 10 seconds while the recorder starts. The count, the streak and the retries are cleared. A safe or degraded start then gives a long pulse (about 600 ms), waits for it to end while it feeds the watchdog, and restarts the chip once, to try a full start. A button that is still held after that restart does not make a loop. The hold passes through the 2 second mark, where a hold at power on switches the logging mode (a long pulse, and a double pulse for on). A hold that reaches 10 seconds puts the logging mode back as it was. A hold of 2 to 9 seconds leaves the switch done, and a full start with a card saves it on the card.
4. **A limited number of retries.** A safe or degraded start that has been quiet for 30 minutes restarts the chip to try a full start. Quiet is counted from the last moment that was not idle, and not from the start of the run. These are not idle: a phone is connected, an update window is open, a power off was asked for, a recording is open, the pairing window is open, and the three minutes in which the owner's phone may send the keys after the pairing hold. It does this 3 times at most between power ons. After that it stays where it is, and it can still be reached.

A good run of a safe start does not give it new retries. Only a good full start does.

## The crash note

The note is 28 bytes of RAM that no reset clears. It has a marker and a CRC 32. It holds:

* the id of the image (a hash of the version, the profile hash and the MCUboot image hash), so a new image starts fresh
* the crashes in a row (`run`), the crashes since the last power up (`total`), and the crashes in a row with no long good run between (`streak`), all stopping at 255
* the reason (`watchdog`, `fault`, `lockup`), the step that the start had reached, a task code (`app`, `audio`, `supervisor`, `other`, `irq`)
* the loops that the watchdog found stuck
* the seconds of running before the crash (stops at 65535), and the address of a fault
* the number of retries used
* two flags: the next reset is a crash (set by the fatal error handler and by the supervisor), and the start is under way (set at the start, cleared at the step `run`)

The task of a fault is found by the address of the thread. The owners of the application thread, the supervisor thread and the microphone reader register them (`mf_port_task_set`), and the main thread counts as the application while the start runs. Thread names would need `CONFIG_THREAD_NAME`, which puts a 32 byte name buffer in every thread of the image (about 10 threads on the nRF5340 images, so 300 bytes of RAM and the name strings in flash). The registry is 3 words of RAM and a few instructions.

It holds no audio, no name, no key and no wall clock time. The uptime comes from the chip's own clock, so the note is right when the recorder never had the time from a phone.

A write that is cut by a reset or a power loss leaves a record whose CRC does not match. It counts as no record. The start then counts the crash that the chip reports, with a fresh note, and believes nothing older. A power loss clears RAM on all our boards, so the note is not a long term log. It lives from one restart to the next.

### Where the note lives, board by board

The note (28 bytes) and the older watchdog record (8 bytes) are in the same place on a board.

| Board | Placement | Why |
| --- | --- | --- |
| CV1 | The 4 KB retained RAM area at 0x2006f000, which is the one `zephyr,memory-region` node of the board file and the partition `sram_retained_mem` of `pm_static_stock.yml`. In the ELF, `retained_ram` is at 0x2006f000 and `crash_ram` at 0x2006f008 | The stock MCUboot fills a 256 KB RAM array (the network core's slot, a flash simulator) with 0xFF at every reset. A plain noinit variable of the application lay at 0x20036cb8, inside the array. Omi's own map gives the loader RAM up to 0x2006f000 and keeps this area for the application. Nothing else of the application is in it, and the application's RAM ends at 0x2006f000 |
| Clip | A new 4 KB area at 0x2006d000 (`mf.overlay`, and `sram_retained_mem` added to `pm_static_stock.yml`). In the ELF, `retained_ram` is at 0x2006d000 and `crash_ram` at 0x2006d008 | The same loader and the same array. The plain variable lay at 0x200356f0. Seeed's map names no RAM. A loader built with Seeed's options ends its RAM at about 0x2004b000. The area is above that, and below the network core's update area (`pcd_sram`, 0x2006e000). The application's RAM now ends at 0x2006d000 |
| DK1, DK2 | A plain noinit variable (0x20030ca0 on the DK2) | The UF2 bootloader (Seeed's, from the Adafruit nRF52 loader) does not copy a RAM array over the image. No source on this machine shows what it writes in RAM, so this is not proven. A check on a board decides it: after the first crash of a build, the note must read back. If the note is gone each time, give the nRF52840 the same area |
| ESP32-S3 boards | A plain noinit variable in the data RAM (0x3fcb63a4 on the XIAO) | The ESP-IDF second stage loader runs from the top of the data RAM and the application's variable is far below it. Not proven either, same check |

What keeps it that way:

* `CONFIG_MF_NOTE_FIXED_RAM=y` on the CV1 and the Clip. Without a `zephyr,memory-region` node, `ports/zephyr/mf_wdt.c` stops the build (`#error`), and two `BUILD_ASSERT`s check the node count and its size.
* `tools/check_stock_layout.py` (run by `tools/check_release_config`) reads `partitions.yml` and the built `zephyr.elf`: `sram_retained_mem` is the expected address and size, it does not overlap the application's RAM, the PCD area or the Clip's loader RAM bound, exactly one section of the image is in it, and `crash_ram` and `retained_ram` are inside. Run on the builds from before this change, it fails (the note was at 0x20036cb8 and 0x200356f0). `tools/tests/test_stock.py` covers a moved area.
* A check on a board still decides it: after the first crash of a build, the note must read back.

## What goes on the wire

The note goes out in the capability record that every relay reads at connect, as the `health` entry of `clusters`. `clusters` is the place for live values (`docs/profiles.md`). Its entries are numbers, booleans and strings with fixed key names, so a server that knows only the first protocol accepts the record. It does not read the entry.

    "clusters":{"health":{"crash_count":3,"crash_pc":"0001a2b4","crash_reason":"fault",
      "crash_run":3,"crash_stage":"mount","crash_task":"app","crash_up_s":41,
      "faults":"mic storage","mode":"safe"},"runtime":{"free_app":0,"rev":0}}

| Key | Meaning | When it is there |
| --- | --- | --- |
| `crash_count` | Crashes since the last power up | A crash was noted |
| `crash_pc` | The address of a fault, 8 hex digits | A fault with an address |
| `crash_reason` | `watchdog`, `fault` or `lockup` | A crash was noted |
| `crash_run` | Crashes in a row at the start | It is not 0 |
| `crash_stage` | The step of the start that the last crash came in | It is known |
| `crash_task` | `app`, `audio`, `supervisor`, `other`, `irq` | It is known |
| `crash_up_s` | Seconds of running before the crash | It is known |
| `faults` | Parts that did not start: `mic`, `storage`, `encoder`, joined by one space | There is a fault |
| `mode` | `degraded` or `safe` | The start was not a full one |

A healthy recorder has no `health` entry. Its capability record is the same bytes as before (the shared fixtures check this). The record `boot_reason` is unchanged. The new reset causes `wake` and `lockup` are reported as `other`, as before, because the first protocol has no word for them.

The capability record can now be 1260 bytes long at most (every field present). The buffer is 1408 bytes (`MF_CAP_JSON_MAX`).

## A start that goes on

The start now goes in this order (`app/src/mf_app.c`):

1. The interfaces that cannot fail: clock, power, indicators, update doors, update record, watchdog (`mf_port_hal_init_early`).
2. The image id, the watchdog, and the decision about this start.
3. Bluetooth. If it fails, the start ends with an error, as before. Nothing can be reached without it. The chip restarts after the watchdog time.
4. The card's port. If it fails (the Clip's card supply, or a card detect pin), a stand in that says "no card" takes its place, and the fault `storage` is kept.
5. The microphone. If it fails, a stand in that delivers no sound takes its place, and the fault `mic` is kept.
6. The settings and the crypto (never fatal). The note says step `keys` while they open, so a hang there does not make a degraded start leave out the microphone.
7. The encoder. If it fails, the same stand in takes the place of the microphone, and the fault `encoder` is kept.
8. The keys, the card mount, the rules, and the rest, as before.
9. The last step, the microphone's supply and clock (`mic`). If switching it on fails, the same stand in takes its place, the fault `mic` is kept and the capability record is made again, so a capture is refused as in the case of step 5.

With a missing microphone, a command to capture or listen is refused as `busy` and the capability record says `faults: mic`. With a missing card the recorder reports `no_storage` as it does for a pulled card. The recorder stays reachable and says which part failed. It does not restart because of a fault that it reported.

The watchdog now starts before Bluetooth, the card and the microphone. A driver that hangs in start up is reset like any other hang, and the step it hung in is in the note.

## Limits

* With the stock loaders there is no way back to the old version. Safe mode helps only when the new image can still start Bluetooth and read its keys. It does not help when the fault is in the clock, the radio or the very first steps of the start.
* The count and the note live in RAM. They work only when the bootloader in front of the image leaves that RAM alone. The existing watchdog record has the same need. On the CV1 and the Clip the note is in an area that the stock loader does not write (see "Where the note lives"); on the other boards that is not proven. Only a check on a board settles it.
* A fault that the fatal error handler never sees (a chip that stops with no reset) is a watchdog reset, 20 to 32 seconds later. It is counted as a crash all the same.
* A crash that comes after 120 seconds of good running starts `run` at 1 again, so only the streak catches it: 10 crashes in a row with no 30 minute good run between. A recorder that crashes every 40 minutes is never sent to safe mode. Its note says `crash_count`, so a server can see it.
* A hang in the start up with a cleared cause counts only when the cell does not read low (see "A start that did not finish"). A flat battery that the chip hides is left uncounted, and so is a real hang while the cell is low.
* A bench build (`MF_DEV=1`) has no watchdog and no restart on a fault. The core stays where it stopped for a debugger.

## Tests

* Host: `tests/test_safe.c` (the record, a cut write, every bit flip, the causes, the ladder, the limits, the retries and their quiet time, the streak, the start mark and the cell, the task of a fault, the clock, the capability JSON and its size).
* native_sim (`tests/zephyr/app/src/test_safe.inc`): a crash loop that ends in safe mode, the same locks in safe mode, the normal causes, a fault note and its thread, a stall that ends (also with no cause), the retries, their quiet time and their limit, the button hold, the long pulse and the logging mode, a start with no microphone or no card, a microphone that does not switch on, the keys step, a hang with a cleared cause and a flat battery, and 10 crashes after good starts.
* Build time: `tools/check_stock_layout.py` and `tools/tests/test_stock.py` for the place of the note, and the `#error` in `ports/zephyr/mf_wdt.c`.

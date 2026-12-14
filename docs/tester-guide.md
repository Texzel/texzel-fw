# Tester guide

This is for people who help check Texzel firmware on their own hardware. It takes about 20 minutes. You need the board, a USB cable, a
phone or laptop that plays sound, and Chrome or Edge on a computer (the page uses Web Serial and Web Bluetooth).

Nothing leaves your computer unless you send the file yourself. The file holds numbers about the board and its run. It holds no audio
(unless you switch clips on, see below), no name, no address and no serial number of your board. The tester id in it is random and
made on your computer for that one file.

## Benchmark run (the main test)

1. Flash the benchmark image for your board (`bench-<board>` from the release, or `tools/mfb bench-<board>`). It replaces the normal
   firmware until you flash that again. Insert a formatted card if the board has a card slot.
2. Open `web/bench/index.html` in Chrome. Press Connect USB (or Connect Bluetooth).
3. Put the board on a table in a quiet room. The board runs by itself once the page is connected, and the page lists the phases as they run:
   quiet (microphone noise), tone (press Play reference tone on the page when the board asks (or tick the box to do it by itself), 30 cm from the board), Opus encoding, card writes,
   wake and boot, idle, advertising, recording, Bluetooth connection.
4. When the page says the run is done, press Save bundle (.mfdiag). You get one file. Send it to whoever asked you to test.

A phase the board cannot do (no card, no radio) is shown as skipped with the reason. That is a normal result. If a phase says
"waiting for hardware", the board needs something extra (a current meter), which is optional.

Optional: a PPK2 or an INA219 on the battery lead gives the battery drop per phase. Convert its capture with `tools/mfdiag ppk2` (see `tools/fielddiag/README.md`).

## Logging mode (a longer test with the normal firmware)

The normal firmware can keep statistics while you wear or use the device for a few days. It is off by default.

* Switch on: hold the button while the board starts, for two seconds. One long pulse means off, a long pulse then a double pulse means on.
  Or use the page: Connect Bluetooth, Logging on.
* It records one line a minute (battery, how often the speech detector triggered, card write stalls, advertising phase) and a line per
  connection. The log is kept on the card in a window the recordings never use, and survives restarts.
* Audio clips are separate and off. Only the page's Allow audio clips button turns them on, and the clips are about two seconds
  around a detector start. Logging off removes the permission, and Clear log removes the clips already kept. Do not turn them on near people who have not agreed.
* Export: Connect Bluetooth, Fetch results over Bluetooth, then Save bundle (.mfdiag). Switch logging off the same way you switched it on.

## What the report says

`tools/mfdiag report <file>` prints the results for your board next to the targets. `tools/mfdiag compare` lines up
several testers' files for one board; `tools/mfdiag profile` gives the medians and flags the odd ones out, and suggests settings.
Details of every number are in `docs/diagnostics.md`.

## If something goes wrong

* The page cannot find the board: use a data USB cable, and unplug other serial programs.
* The board restarts during a phase: save anyway. The reset reason is in the file and helps.
* Wrong board model in the report: the model comes from the image you flashed.

# The capture command (firmware half)

A server can start and stop a recording of a wearable's microphone through the relay that holds it. This file is the exact protocol the firmware speaks, so that
The Texzel server can add it to its models, schemas and fixtures. The firmware does not change the server. Where this file and
the server's notes on meeting recording differ, this file is what the firmware does, and the differences are listed in section 8.

Everything below is relay protocol version 1. Every message the device writes is canonical text: keys sorted, no spaces, as for all other messages.

## 1. What the command does

The relay sends `capture` with `on: true`. The device records the microphone until the relay sends `on: false`, or until the device stops by itself. The
recording is one recording (the id the server chose), written as segments of `segment_s` (600 s by default) in class `meeting`, each with the normal anchors
(`wall_start_ms`) once the relay has corrected the clock with `set_time`.

It is the ambient recording path forced on: no speech detector, no pre-roll. It does not use the memo lane, so a memo gesture during it still makes a memo
(section 5). A capture is not a memo: it has normal priority, it never starts the priority advertising, and it never sends `priority_ready`.

## 2. The command (relay to device)

Start:

```json
{"cmd":"capture","max_s":3600,"on":true,"recording_id":"r9"}
```

Stop:

```json
{"cmd":"capture","on":false}
```

| Field | Type | Rule |
|---|---|---|
| `cmd` | string | `capture` |
| `on` | boolean | required |
| `recording_id` | string | required when `on` is true, `r<number>` with the number from 1 to 4294967295. Chosen by the server. |
| `max_s` | integer | required when `on` is true, 1 to 86400 (1440 minutes, the bound of `RecordingRules.priority_max_min`) |

Rules for the relay and the server:

* **`max_s` is bounded by the rules' `priority_max_min`.** The relay sends `min(requested, priority_max_min * 60)`. The device cannot see the rules, so its own
  limit is only the schema bound of 86400. A command outside 1 to 86400 is refused by the parser like any invalid command: the device does not answer, and the
  status follows as it does after every command. An `on: false` has no other field, and other members are ignored.
* **The device does not queue.** A start is acted on when it arrives. The server's `expires_at_ms` of `capture.start` is the relay's to enforce; the device has
  no clock it could compare it with before `set_time`.
* **The recording id must be new to the device.** The device refuses an id that one of its live segments already carries, or the number of its own current
  ordinary recording (reason `recording_id_in_use`). After a start it keeps its own numbers above the server's, so its next ordinary recording takes the number just
  after the server's. A server that picks the next free number can collide with it: pick ids well above any seen from that device (a gap of 1000, say), and on
  `recording_id_in_use` pick another and send again.

## 3. The answers (device to relay)

One note type, `capture`, for every answer and for the device's own announcements:

```json
{"by":"command","elapsed_s":0,"max_s":3600,"note":"capture","recording_id":"r9","state":"started"}
```

| Field | Type | Meaning |
|---|---|---|
| `note` | string | `capture` |
| `state` | string | `started`, `stopped` or `refused` |
| `by` | string | `command` when this answers a `capture` command, `device` when the device ended a capture by itself |
| `reason` | string, optional | absent on `started`. Required on `stopped` and `refused`. Values in the table below. |
| `recording_id` | string, optional | the recording the note is about. Absent only for a `stopped` answer to a stop command when nothing was running. |
| `elapsed_s` | integer | seconds since the capture started (0 on a refusal) |
| `max_s` | integer, optional | only on `started`: the length the capture runs to |

The three states, as they are written:

* **Started** (the answer to a start, also the answer to a repeated start with the same `recording_id`, which changes nothing and keeps the first `max_s`):
  `{"by":"command","elapsed_s":0,"max_s":3600,"note":"capture","recording_id":"r9","state":"started"}`
* **Stopped by the command:**
  `{"by":"command","elapsed_s":70,"note":"capture","reason":"owner","recording_id":"r9","state":"stopped"}`
  A stop when nothing runs is answered the same way without a recording id: `{"by":"command","elapsed_s":0,"note":"capture","reason":"owner","state":"stopped"}`.
* **Stopped by the device:**
  `{"by":"device","elapsed_s":3600,"note":"capture","reason":"max_length","recording_id":"r9","state":"stopped"}`
* **Refused:**
  `{"by":"command","elapsed_s":0,"note":"capture","reason":"low_battery","recording_id":"r9","state":"refused"}`

### Reasons

| `reason` | On | Meaning |
|---|---|---|
| `owner` | stopped | the relay's `on: false` |
| `max_length` | stopped | `elapsed_s` reached `max_s` |
| `button` | stopped | the owner held the button for 3 s (section 5) |
| `low_battery` | stopped, refused | the cell is at or below 10 %, and the cable is not in. Refused at the start, or stopped by the device. |
| `storage_full` | stopped, refused | the card refused to open or extend a segment. What "full" is, is the store's policy (`storage.on_full`). |
| `storage_error` | stopped, refused | the card failed (an I/O error) |
| `no_storage` | refused | no card is mounted (missing, blank or foreign) |
| `power_off` | stopped, refused | the device is powering off. The segment is closed first. Refused when a `power_off` command is already being carried out. |
| `busy` | refused | another capture runs (a different `recording_id`) |
| `recording_id_in_use` | refused | the device already holds that recording id |

### When the device sends a note of its own

A note with `by: "device"` is sent once, when the device ends a capture by itself (`max_length`, `button`, `low_battery`, `storage_full`, `storage_error`,
`power_off`), and only while a relay holds the device. A device that no relay holds does not keep the note: the next relay learns the state from the status
(section 4) and the segments. The relay turns the note into the server's `capture.status` (`stopped`, or `failed` with the reason).

## 4. Status

The status message (written after every command, on connect, and when the relay asks) gains one optional member, present only while a capture runs:

```json
"capture":{"elapsed_s":5,"max_s":600,"recording_id":"r9"}
```

An idle status is unchanged, byte for byte, so every existing status fixture stays valid. `recording` is true while a capture runs. A relay that connects to
a device that is capturing sees the member in the first status, and so knows a capture is running that it did not start.

Keys of the status object, in order: `adv_phase`, `at`, `battery_pct`, `capture` (new), `charging`, `device_id`, `pending`, `policy_version`, `protocol`,
`recording`, `storage`.

## 5. Interaction with the button, the link and power

* **A memo gesture still makes a memo.** The memo goes to the memo lane as always (class `instruction`, `priority_ready`, priority advertising). The
  capture's segment in progress is sealed at the press, and the next segment starts at once with no gap, so no audio of the capture is lost. The segment
  written while the memo was captured carries `ptt_span`, as an ambient segment does. Segments of a capture are never marked `context`.
* **A long press stops the capture.** With the `tap_tap` memo gesture, a button held for 3 s (`MF_LONG_PRESS_MS`) ends the capture with reason `button`. The
  memo the press began is dropped (it is not a memo), and a double pulse says the capture stopped. With the `hold` gesture the button is the memo's, so it never
  stops a capture: the relay, `max_s`, the battery, the card or power off do. A press that began before the capture started counts from its first edge.
* **A lost relay changes nothing.** The device records to the card until `max_s`, as for any other reason. When a relay holds it again, the status shows the
  capture, and the closed segments are offered with `class: "meeting"` by the normal rules below.
* **Upload.** Segments of class `meeting` follow the upload policy like the normal backlog (they are never memos and never ignore the policy). With
  `immediate` the closed segments are offered at once while a relay holds the device. With `bursts`, `charging` or `manual`, they wait as ordinary segments do.
  They are listed after memos and context, oldest first, with the normal segments. The open segment is not offered.
* **Power off.** The application stops the recorder before it powers off (the `power_off` command, a low cell, the battery guard). The open segment is closed,
  hashed and anchored, and the capture ends with reason `power_off`. The note for it is best effort: the radio stops right after, so a relay may
  see only the link drop (the segment is whole either way, and the next status has no `capture`). A power cut with no warning is repaired by the ring at the next mount as for any open segment
  (flag `recovered`), and loses at most the audio since the second to last sync (the recorder syncs once a second), so a few seconds.
* **Storage.** The ambient lane carries the capture. When the card is full, the existing policy decides: with `stop`, the capture ends (`storage_full`); with
  `overwrite_confirmed`, segments the server has confirmed make room and the capture goes on. The memo lane is separate and a memo is never refused because a
  capture filled the ambient lane.

## 6. The segment record

A segment of a capture is an ordinary segment record. What is new is one value of `class`:

```json
{"class":"meeting","device_id":"dk2-0001","length_ms":600000,"packets":30000,"protocol":1,"recording_id":"r9","seq":0,"sha256":"...","start":{"clock_ms":1700000002000,"mono_ms":2000},"state":"new","wall_start_ms":1700000002000}
```

* `class` gains `meeting`. The class byte (priority plan 2.1) is `3`; `CLASS_BYTE` becomes `{"instruction":0,"context":1,"normal":2,"meeting":3}` and
  `DEVICE_CLASSES` gains it. The offer entries use the same value.
* `seq` counts from 0 in the capture's recording. The recording is `recording_id` of the command, so the server knows which segments belong to which capture.
* `wall_start_ms` is present when the clock was corrected, which `set_time` does at each connection. A capture started before any `set_time` has no anchor until
  a relay corrects the clock; the server can place those segments with `start.clock_ms` after the correction, as it does for all segments.

## 7. The capability record

The capability record gains one member, `capture`, written for every board (the pipeline is 16 kHz mono on all of them). It is placed between `buttons` and
`device_id`:

```json
"capture":{"command":true,"inputs":[{"channels":1,"id":"mic","kind":"mic","rate":16000}],"max_s":86400}
```

| Field | Type | Meaning |
|---|---|---|
| `capture.command` | boolean | the device obeys the `capture` command |
| `capture.inputs` | list | the inputs a capture can record. One entry, `mic`. |
| `capture.inputs[].id` | string | `mic` |
| `capture.inputs[].kind` | string | `mic` (the `kind` of section 5.3 of the research note: `mic`, `system` or `tab`) |
| `capture.inputs[].channels` | integer | 1 |
| `capture.inputs[].rate` | integer | 16000 (Hz) |
| `capture.max_s` | integer | 86400, the largest `max_s` the device accepts |

The relay builds the wearable's `CaptureCap` from this: `source_kind: "wearable"`, `control: "relay"`, `clock: "relay"`, one input
`{"id":"mic","kind":"mic","channels":1,"rate":16000,"scope":"device"}`. `scope` is the server's to add: the device does not say what it hears.
This replaces the sentence in section 5.3 that wearables need no change to their capability record: they do, by this one member.

## 8. Where the firmware differs from the research note (sections 5.5 and 5.6)

1. **It is not the memo lane.** The note says the device uses "the priority recording that the button starts". That path (the memo lane) holds one
   segment of at most `ptt.max_s` (120 s), has priority class and priority advertising, and is the button's. A meeting needs minutes to hours, normal priority
   (normal priority, never memo priority), and a memo gesture that still works during it. So the firmware forces the ambient path on instead:
   the same ring and storage policy, the same anchors, a separate recording. The memo lane stays free.
2. **`priority_max_min` is the relay's to apply.** See section 2.
3. **The answer is a note, not only a status.** `capture.status` states `starting`, `recording`, `stopping`, `stopped`, `failed` and `needs_user` map as:
   `started` is `recording`; `stopped` is `stopped`; `refused` is `failed` with the `reason`. The device has no `starting` or `stopping` state (it starts and stops
   inside one command), and no `needs_user`. The `elapsed_s` of the note and the status is the elapsed time.
4. **`not_connected` is the relay's.** A device that no relay holds cannot answer; the relay reports `failed` with `not_connected` itself, as in 5.5.
5. **Levels are not sent.** The device has a level only inside its speech detector, which a capture bypasses. No `level_db`, `peak_db` or `silenced` fields exist.

## 9. What the server must add (the list)

1. `models.py`: `Klass` and `CLASS_BYTE` and `DEVICE_CLASSES` gain `meeting` (3). The offer entry and the segment record accept it.
2. `models.py`: a command `CaptureCmd` (`cmd: "capture"`, `on: bool`, `recording_id: str | None`, `max_s: int | None`, with `recording_id` and `max_s` required when
   `on` is true and `max_s` from 1 to 86400), added to the command union.
3. `models.py`: a note `CaptureNote` (section 3), added to the notification union, with `reason` as an enum of the ten values of the table.
4. `models.py`: an optional `capture` member of `Status` (section 4), and an optional `capture` member of `CapabilityRecord` (section 7), both `extra="forbid"`
   objects. An older device that has no `capture` member stays valid, so the member is optional on the server's side.
5. Schemas (`command.json`, `notification.json`, `status.json`, `capability.json`, `segment.json`) regenerated from the models.
6. Fixtures: `command_capture_start.json`, `command_capture_stop.json`, `notification_capture_started.json`, `notification_capture_stopped.json`,
   `notification_capture_refused.json`, `status_capturing.json`, `segment_meeting.json`, and the capability fixtures of every board with the `capture` member.
   Invalid fixtures: `invalid/command_capture_no_id.json`, `invalid/command_capture_max_s_zero.json`, `invalid/command_capture_max_s_too_long.json`.
   The texts in the examples of this file are the ones the firmware's tests compare byte for byte
   (`tests/test_proto.c`, `tests/test_capture.c`); `tools/sync_fixtures.py` copies the server's fixtures over `tests/fixtures`. When the capability fixtures have
   the `capture` member, `tests/test_proto.c` compares them as they are (until then it adds the member itself).
7. The relays (phone and tray) and the simulated wearable: map `capture.start` to the command and `capture.stop` to `on: false`, clamp `max_s` to
   `priority_max_min * 60`, turn the note into `capture.status` (section 8, item 3), report `not_connected` themselves, and build the wearable's `CaptureCap`
   from the capability member. They must expect a note with `by: "device"` at any time, and a status with `capture` on connect.
8. The `meeting` class on the server must expect segments of a wearable capture to arrive through the offline path as well, in any order, with the
   same recording id for every segment of one capture.

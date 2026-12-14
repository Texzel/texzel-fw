# Voice Ask: the device side of the protocol

This page is the spec for what the recorder says and does for button actions and the voice Ask. It is written for the server work (schemas and models) and for the relay. The firmware side is built and tested here. The server side is not built. The protocol version stays 1. Every change is an added field or an added command, so an old server and an old recorder still work together.

The fixtures for every message on this page are in `tests/fixtures/voice_ask/`. Each one is checked byte for byte by `tests/test_voice_ask.c`. The server must produce and accept the same text.

## 1. Press patterns

The recorder reads one button every 20 ms. It knows four patterns.

| Pattern | Wire name | How the recorder knows it |
| --- | --- | --- |
| One press | `single` | The window ran out after the first release. If no other pattern is on, it is known at the press. |
| Two presses | `double` | The second press came inside the window. Known at that press if Triple is off, else when the window runs out. |
| Three presses | `triple` | The third press came inside the window. Known at that press. |
| Hold | `hold` | The first press is still down after 600 ms, and Hold is on. Hold is push to talk: the capture ends when the button is let go. While Hold is off, a long press counts as one press. |

The window is `tap_window_ms` (400 ms by default). It starts at each release.

The capture starts at the first press edge for every pattern. No speech is lost while the recorder counts. When the pattern is known:

* If the action is `off`, the capture is dropped and the **Nothing heard** cue plays. Nothing is stored.
* Otherwise the start cue of the action plays and the capture goes on under the rules of the action.

A press after the pattern is known ends the capture (the **End of turn** cue). The old rules stay: a capture with no speech in 5 s is dropped, a capture never stopped ends at `ptt.max_s`, and a 3 s hold during a commanded capture stops that capture.

If three presses are made while Triple is off but Double is on, the second press already started an Ask, and the third press ends it. A capture that ends with no speech is dropped.

## 2. Capability record

Two new members. Both are written only when `presses` is not empty, so a board that does not know them looks as before.

| Member | Type | Meaning |
| --- | --- | --- |
| `presses` | array of `single`, `double`, `triple`, `hold` | The patterns the firmware reads. |
| `outputs` | array of `haptic`, `tone`, `led` | What the board can do to tell the owner something. The array may be empty. |

Other changes in the records of the boards:

| Board | `buttons` | `ptt.haptic` | `outputs` |
| --- | --- | --- | --- |
| Omi DK2 | 1 | false | `tone`, `led` |
| Omi DK1 | 1 | false | `led` |
| Omi CV1 | 1 | true (was false, the motor is wired) | `haptic` |
| reSpeaker Clip | 1 (was 2, one button is wired) | true | `haptic` |
| ESP32-S3 boards | 1 | false | none |

The five `capability_*.json` fixtures in `tests/fixtures/` carry these members. They are held back in `tools/sync_fixtures.py` until the server's copy has them.

## 3. The buttons block of the policy

`policy.buttons` is an object. It is written by the server with the recording rules, so it has the version of the rules.

```json
"buttons":{"double":{"action":"ask","cue":"ask","listen_after_reply":true,"silence_end_ms":1500},"hold":{"action":"off"},"single":{"action":"memo","cue":"memo","listen_after_reply":false,"silence_end_ms":0},"tap_window_ms":400,"triple":{"action":"off"}}
```

| Key | Type | Range | Meaning |
| --- | --- | --- | --- |
| `single`, `double`, `triple`, `hold` | object | all four are required | What the pattern does. |
| `tap_window_ms` | integer | 150 to 1000, default 400 | The wait after a release. The Settings page offers 250, 400 and 600. |
| `action` | string | letters, digits, `_ - . :`, 1 to 15 characters | The id of the action. `off` means the pattern does nothing. The device never reads the id. It copies it into the segment. |
| `cue` | string | `memo`, `ask`, `none` | The cue that plays when the pattern starts the action. Required unless the action is `off`. |
| `listen_after_reply` | boolean | | For the relay: send `listen` after a spoken reply. The device does not act on it. Required unless the action is `off`. |
| `silence_end_ms` | integer | 0, or 1000 to 30000 | 0 means only a press ends the capture. Otherwise the capture also ends after this much silence. Required unless the action is `off`. |

An action that is `off` carries only `action`. The writer sorts keys, so the order in the fixture is the order on the wire.

**The name of the silence setting.** It is `silence_end_ms`, not `silence_end_s`. The default wait is 1.5 s, which is not a whole number of seconds, and the firmware reads whole numbers only. The server should use this name in the schema and show seconds in Settings.

**No block.** A policy with no `buttons` block is valid. The recorder then uses the default map (Press is Memo, Double is Ask, Triple and Hold are off, silence end of 1500 ms for Ask), and it writes no block when it echoes the policy. This keeps `policy_default.json` valid.

**A bad block is refused.** The whole policy is refused with `-EINVAL` if a pattern is missing, an action id has other characters, a cue is not `memo`, `ask` or `none`, the silence wait is under 1000 ms (and not 0) or over 30000 ms, or the window is out of range. The fixtures in `tests/fixtures/voice_ask/invalid/` are the cases.

The recorder keeps the policy as it does today: a policy that arrives while a capture runs takes effect at the next recording.

## 4. Segment record

New members. Each is written only when it has a value, so an old segment looks as before.

| Member | Type | Meaning |
| --- | --- | --- |
| `press` | `single`, `double`, `triple`, `hold` | The pattern that started the capture. Not written for a capture with no pattern (a turn opened by `listen`, or the hold gesture of the old rules). |
| `action` | string | The action id the policy gave the pattern. For a turn, the id of the `listen` command. |
| `cue_marks` | array of `{at_ms, len_ms}`, at most 3 | When a cue sounded or buzzed, as an offset from the start of the segment, and how long it lasts. The server cuts 150 ms around each before ASR. |
| `thread_id` | string | Only for a turn opened by `listen`: the thread the command named. |
| `turn` | integer | Only for a turn, when the command named one. |

Fixtures: `segment_ask.json` (double press with one cue mark), `segment_memo_single.json`, `segment_listen_turn.json`.

The cue mark of a start cue is the longer of the buzz and the tone of the cue (section 6), so it covers both.

**On the card.** The fields live in the entry of the segment, after the 4 bytes of its checksum (bytes 160 to 232), with a mark byte and a check byte of their own. An older image never reads them, so a card written by this firmware still mounts after an update is reverted. An entry written by an older image, or one whose check byte fails, reads as "no voice fields". The segment itself stays valid. The format version of the ring does not change.

## 5. Silence end

When `silence_end_ms` is not 0, a capture ends by itself when:

1. at least 0.5 s of speech was heard (25 voiced frames), and then
2. there was silence for `silence_end_ms` plus a 300 ms confirm, with no speech in between.

The device ends it with the **End of turn** cue. The server checks the end again and trims the tail (plan 7.5). A press always ends the capture, whatever the setting.

An Ask (an action whose start cue is `ask`) that ends while no relay holds the device plays **Not sent** and not End of turn. The audio is kept on the card and goes at the next connection.

## 6. The cue table

A cue has three forms. The board plays the forms it has. Buzz and LED lists are on and off times in ms, starting with "on". A tone list is a frequency in Hz (0 is a pause) and a time in ms.

| Cue | Wire name | Buzz | Tone | LED |
| --- | --- | --- | --- | --- |
| Memo start | `memo` | 80 | 880 Hz 80 ms | 80 (1 blink) |
| Ask start | `ask` | 80, 80, 250 | 660 Hz 100 ms, pause 50, 990 Hz 100 ms | 80, 80, 80 (2 blinks) |
| End of turn | `end_of_turn` | 80, 80, 80 | 990 Hz 100 ms, pause 50, 660 Hz 100 ms | 80, 80, 80 |
| Nothing heard | `nothing_heard` | 600 | 330 Hz 400 ms | 600 |
| Processing | `processing` | none | none | 300 on, 700 off, three times |
| Done | `done` | 80 | 1320 Hz 80 ms | 80 |
| Error | `error` | 80, 80, 80, 80, 80 | 330 Hz 100 ms, three times, 60 ms apart | 60, 60, 60, 60, 60 (3 fast blinks) |
| Not sent | `not_sent` | 250, 250, 250 | 330 Hz 500 ms | 250 on and off, three blinks |
| Conversation over | `conversation_over` | 250, 120, 80 | 990, 770, 550 Hz, 100 ms each, 50 ms apart | 600 |

The device plays Memo start, Ask start, End of turn, Nothing heard and Not sent by itself. The relay asks for the other four with the `cue` command. The table is in `core/mf_cue.c`. A board with no cue hook plays the nearest of the three old pulses (short, double, long), so every board still gives feedback.

## 7. Commands

Both commands need the server key (class 1 in `mf_auth_need`). The phone key cannot sign them. On a recorder that is not enrolled they are accepted unsigned, as every other command is.

### `cue`

```json
{"cmd":"cue","kind":"done"}
```

`kind` is `done`, `error`, `processing` or `conversation_over`. A relay cannot play the device's own start cues, so any other kind is refused. The answer is `{"cmd":"cue","kind":"done","note":"ack"}`. A board with no motor, speaker or LED answers the same and plays nothing.

### `listen`

```json
{"action":"ask","cmd":"listen","thread_id":"t1","turn":2,"wait_s":8}
```

| Key | Type | Range | Meaning |
| --- | --- | --- | --- |
| `thread_id` | string | 1 to 15 characters, same set as an action id | Required. The thread of the conversation. |
| `wait_s` | integer | 1 to 30 | Required. How long to wait for the owner to start speaking. |
| `action` | string | not `off` | Optional, default `ask`. Copied into the segment. The silence wait is the one of the policy entry with this action, else 1500 ms. |
| `turn` | integer | 1 to 65535 | Optional. Copied into the segment. |

The recorder opens the memo lane at once and plays no cue. It ends the turn like an Ask: on silence, or on a press.

Notes, all with `cmd` `listen` and the `thread_id`:

| `note` | `reason` | When |
| --- | --- | --- |
| `started` | none | The microphone is open. This answers the command. |
| `refused` | `busy`, `low_battery`, `storage_error`, `power_off` | The microphone is in use (a press, a memo, a meeting, or another listen), the cell is at or under 10 percent off the charger, the card cannot take a segment, or the device is about to power off. This answers the command. |
| `timeout` | none | Nobody spoke within `wait_s`. The capture is dropped. No cue. The note comes by itself. |
| `stopped` | `button` | The owner pressed before they spoke. The capture is dropped. The note comes by itself. |

If the owner does speak, there is no note. The turn is a segment with the thread id (`segment_listen_turn.json`), and the relay pulls it as it pulls any memo.

The recorder keeps one `timeout` or `stopped` note at a time, the latest, as it does for a capture.

### Size and parse limits

A signed `set_policy` with all four patterns on is about 1.3 KB. The largest message the link carries (`MF_PORT_MSG_MAX`) is now 1536 bytes (it was 1024). The parse of a signed envelope allows 256 tokens. `tests/test_sec.c` proves that the largest case fits both. A server must keep the policy and its envelope under 1536 bytes.

## 8. Advertisement

The rank byte of the manufacturer data has a new value, `4` (`capturing`). It is set from the moment a press pattern is known to be an action (not off) until the capture ends, and while a `listen` capture runs. It outranks every other value. A relay that sees it should connect at once, so the link is ready when the owner stops speaking.

The rule for a recorder with no bond is unchanged: it says nothing about itself (holder `0xFF`, rank `0xFF`).

## 9. Boards

| Board | Buzz | Tone | LED | Notes |
| --- | --- | --- | --- | --- |
| DK2 | none | MAX98357A on I2S0 (`ports/zephyr/mf_tone_i2s.c`) | red | The amplifier and its pins are as in the current Omi firmware. A tone is heard by the board's own microphone, hence the cue marks. |
| DK1 | none | none | red | Same image as the DK2 with the tone off. |
| CV1 | motor, P0.25 | none | none | |
| Clip | motor, P1.06 through the PMIC | none | none | The pin is read from Seeed's board files. It is not proven on a unit. |
| ESP32-S3 | none | none | none | The owner gets no cue. |

## 10. What the server must do

1. Add the capability members, the `buttons` block, the segment members and the two commands and their notes to the pydantic models and the JSON schemas. Keep `extra="forbid"` on every model.
2. Copy the fixtures in `tests/fixtures/voice_ask/` into the server's fixtures, and make `make_fixtures` produce the same text.
3. Take the five held `capability_*.json` files from here, then delete the `HELD` set in `tools/sync_fixtures.py`.
4. Use `silence_end_ms` in the schema, or change the name here first and in the same package.
5. Sign `cue` and `listen` with the server key. They have a counter and a time limit like every signed command.
6. Treat a recorder that reports no `presses` as one that reads only the old gesture.

## 11. Fixtures

| File | What it checks |
| --- | --- |
| `policy_buttons_default.json` | The default map as a block. Read and written byte for byte, and equal to the built in default. |
| `policy_buttons_custom.json` | A map with other actions, a hold, and a 600 ms window. |
| `command_set_policy_buttons.json` | `set_policy` with the block. |
| `command_cue_done.json`, `command_cue_error.json`, `command_cue_processing.json`, `command_cue_conversation_over.json` | The four cues a relay may ask for. |
| `command_listen.json`, `command_listen_minimal.json` | `listen` with and without the optional members. |
| `notification_cue_ack.json` | The answer to `cue`. |
| `notification_listen_started.json`, `_refused.json`, `_timeout.json`, `_stopped.json` | The notes of `listen`. |
| `segment_ask.json`, `segment_memo_single.json`, `segment_listen_turn.json` | The new members of a segment record. |
| `invalid/` | Five policies, one `cue` and four `listen` commands that must be refused. |

# sealed audio and signed commands

This document is the contract for the server and the app. The recorder side is built and tested in this repository. Everything here is checked by `tests/` (host and native_sim) and by `tools/sec10_ref.py`, an independent Python implementation written from RFC 9180 and this text, not from the C code. The test vectors in section 12 are made by the Python reference, and the C code reproduces them byte for byte.

It covers audio sealed at rest and over the air, the keys, signed commands, the suite and replay protection. Phone preview is always allowed, so the paired phone can open the audio too. It can not forge anything.

## 1. What this gives

1. Audio is encrypted on the card and over Bluetooth, from the first packet. A stolen recorder or card holds no readable audio, because the recorder keeps no key that opens it (section 4).
2. The server opens every segment. The paired phone opens the audio of the segments made while it was paired.
3. The phone can read and play audio. It can not write a block the server accepts, and it can not sign any command except its own downloads and its own removal.
4. An enrolled recorder runs a command that starts the microphone, deletes, wipes, unpairs, changes the rules or changes the keys only when the server key signed it. A replayed or expired command does nothing.

A recorder that is not enrolled behaves exactly as it did before sealed audio. Enrollment is the switch (section 7).

## 2. Keys

| Name | Where it lives | Use |
|---|---|---|
| Kd, device key | Made on the recorder. The private half never leaves the key store (section 9). | HPKE Auth mode sender key. Proves which recorder sealed a segment. |
| Ks, server key | Private half on the server only. Public half stored on the recorder. | Audio is sealed to it. Its signature makes protected commands run. |
| Kv, viewer key | Private half on the paired phone. Public half stored on the recorder. | Audio is also sealed to it. It can sign `read_segment` and `forget_phone` only. |

All three are P-256 keys. A public key is 65 bytes, the uncompressed point (`04 || X || Y`). A key id (kid) is the first 4 bytes of SHA-256 of the 65 byte public key.

## 3. Suite

* HPKE, RFC 9180, mode Auth (0x02). KEM DHKEM(P-256, HKDF-SHA256) (0x0010). KDF HKDF-SHA256 (0x0001). AEAD AES-128-GCM (0x0001).
* Single shot SealAuth. The sender key is Kd. The recipient is Ks or Kv. The PSK is empty.
* Signatures: ECDSA P-256 over SHA-256, raw 64 byte `r || s`, both big endian, 32 bytes each. The device accepts a signature with any valid `s` (no low-s rule).
* The suite id in a header is 1.

The Python reference checks itself against RFC 9180 appendix A.3.3 (DHKEM P-256, Auth mode). A server library must pass the same test before it is used on audio.

## 4. Key wrap

At the start of each segment the recorder draws 48 random bytes: `Kseg` (16 bytes, the AES-128-GCM key of the segment) and `Kmac` (32 bytes, an HMAC key). It then wraps them twice with HPKE SealAuth, each with its own ephemeral key:

| Wrap | Recipient | Plaintext | HPKE info | HPKE aad |
|---|---|---|---|---|
| S | Ks | `Kseg \|\| Kmac` (48 bytes) | `"seg-wrap-v1" \|\| "S"` (12 bytes, no terminator) | the header context (section 5.1) |
| V | Kv, only when a phone is paired | `Kseg` (16 bytes) | `"seg-wrap-v1" \|\| "V"` | the header context |

Each wrap is `enc (65 bytes) || ct (plaintext length) || tag (16 bytes)`.

After the header is written the recorder holds `Kseg` and `Kmac` in RAM only until the segment closes, then wipes them. It keeps no copy and no private key of the wraps. So the recorder can not open its own card later. Only the holder of the private key of Ks (or Kv, for audio) can.

Why the phone can not forge audio: every block carries a MAC under `Kmac`. The phone holds `Kseg` only. It can decrypt and play a block. A block it writes has no valid MAC, and the server checks the MAC before it accepts a block. The server also checks the GCM tag. The wrap proves the segment key came from the recorder with Kd, because HPKE Auth mode binds the sender key.

### 4.1 After the upload

After the server confirms the upload of a segment, the recorder overwrites the header of the segment (the S and V wraps) at once. A later leak of the server key or of an old phone key then opens nothing that is still on the card. Audio that is not yet confirmed keeps its wraps.

## 5. Segment layout

A sealed segment is a run of store records. The store frames every record as before: 4 bytes (`len` u16 little endian, `counter` u16 little endian) then `len` bytes. The segment hash and `length_bytes` of the store cover these stored bytes, so `mf_store_verify` and the existing transfer protocol work unchanged. The segment list flag `MF_SEGF_SEALED` (0x40) says the segment is sealed.

Record 0 is the header. Records 1 and up are blocks. Each record body is at most 1024 bytes.

### 5.1 Header record

All numbers are big endian.

```
offset   size   field
0        4      magic "TZS1"
4        1      version = 1
5        1      suite = 1
6        1      flags: bit 0 = a viewer wrap (V) follows the server wrap
7        1      n = length of the device id (1 to 31)
8        n      device id (ASCII)
8+n      4      rec  (recording number)
12+n     4      seq  (segment number)
16+n     4      kid_d  (the recorder's key id)
20+n     4      kid_s  (the server key id)
24+n     4      kid_v  (the viewer key id, 0 when there is no viewer wrap)
28+n     65     enc_s
93+n     64     ct_s (48 bytes of ciphertext, then 16 bytes of tag)
157+n    65     enc_v      (only with flag bit 0)
222+n    32     ct_v (16 bytes of ciphertext, then 16 bytes of tag)  (only with flag bit 0)
```

The context (the AAD of both wraps) is the first `28+n` bytes. The header is 157+n bytes without a viewer wrap and 254+n bytes with one. At most 285 bytes.

To open: check the magic, version and suite. Find Kd from the device id and `kid_d`. Compute the HPKE Auth decap with the recipient private key, `pkS = Kd`, then AES-GCM open with the info and AAD above. A wrong kid or a failed tag means the segment is not for this key or has been changed.

### 5.2 Block record

```
offset   size   field
0        4      idx and final flag: u32 big endian, bit 31 = this is the last block, bits 0 to 30 = block number (0, 1, 2, ...)
4        1      npk = number of audio packets in the block (0 to 255)
5        L      ciphertext, L = plaintext length
5+L      16     GCM tag
21+L     16     MAC
```

Plaintext of a block: `npk` packets, each `u16 big endian length || Opus packet` (length at least 1). The plaintext is at most 960 bytes, so a record is at most 997 bytes. The last block may carry no packet (npk 0, L 0).

AES-GCM inputs:

* Key: `Kseg`.
* Nonce (12 bytes): 8 zero bytes, then the block number as u32 big endian (without the final flag bit).
* AAD: `ids || block[0..5]`, where `ids = id_len (1 byte) || device id || rec (4) || seq (4)` (the same ids as the header) and `block[0..5]` is the 5 byte head (idx with flag, npk).
* The tag is 16 bytes, written straight after the ciphertext.

MAC: `HMAC-SHA256(Kmac, "TZM1" || AAD || ciphertext || tag)`, first 16 bytes. HMAC is RFC 2104 with a 32 byte key.

Checks the server makes, in this order: the MAC (constant time compare), the GCM tag, that block numbers count up from 0 with no gap, that exactly the last block has bit 31, and that every packet length fits inside the plaintext. A segment without a final block is incomplete (power was lost). Its blocks before the cut are still valid and should be kept.

The recorder cuts a block when the next packet would not fit in 960 bytes or at 255 packets. With Opus at the usual size a block holds about 12 to 20 packets, so about 250 to 400 ms of audio. At most about 240 ms of audio can sit unsealed in RAM at a time. A power cut loses it, as it did before.

`length_ms` in the segment list comes from the packet count (20 ms each). The store sums the `npk` of the blocks when it rebuilds the list after a restart.

### 5.3 Size cost

For 60 s of 80 byte packets: 252000 bytes plain, 257459 bytes sealed, so +2.17%. This is less than the 3% limit, because a block drops the store's 4 byte header per packet and adds 37 bytes per block plus one header of about 160 to 260 bytes per segment.

## 6. Signed commands

### 6.1 Envelope

The relay writes one JSON object to the command characteristic, keys in this sorted order, no spaces:

```
{"cmd":"signed","ctr":N,"exp":T,"iat":T,"kid":"s","m":{...the command...},"sig":"<base64url, 64 bytes, 86 characters>"}
```

`m` is the ordinary command exactly as before. The device verifies the signature over the exact bytes of `m` as received, so no rewriting of the JSON by a relay can change what was signed. The server must therefore sign and send the same bytes.

Preimage (the bytes that are hashed with SHA-256 and signed):

```
"cmd-sig-v1" 0x00 || kid byte ('s' or 'v') || id_len (1 byte) || device id || ctr (8 bytes big endian) || iat (8) || exp (8) || the bytes of m
```

The device id is the one in its capability message. This binds a command to one recorder.

### 6.2 Who may sign what

| Command | Needs |
|---|---|
| `capture`, `confirm`, `set_policy`, `set_order`, `handover`, `format_card`, `power_off`, `unpair`, `set_viewer`, `update_mode` | the server key (`kid` `s`) |
| `read_segment`, `forget_phone` | the server key or the viewer key (`kid` `v`) |
| `mark_sent`, `ack_priority`, `release`, `set_time`, `offer` | nothing (link level, they change no data) |

A command that needs a signature and arrives plain is refused. A recorder that is not enrolled lets everything run.

The viewer key carries no time: `iat` and `exp` are 0 in its envelope. It has its own counter.

### 6.3 Counter, time and expiry

* `ctr` must be greater than the last counter the recorder accepted for that key (`s` and `v` count separately). The first is 1. A counter that is not greater is a replay.
* The recorder has no trusted wall clock. Its trusted time is the highest `iat` it has accepted (kept across reboots) plus its own monotonic time since then. A `kid` `s` command is refused when that time is later than `exp` (reason `expired`), or when `iat` is 0, `exp` is below `iat`, or `exp - iat` is more than 604800 s (7 days) (reason `format`). A recorder that has seen no signed `iat` yet has no time and does not check `exp` for its first command. The server should use a life of minutes for a start command and one to a few hours for the rest.
* The counter and the time are written to storage before the command runs. If the write fails, the command is refused with reason `store`. So a power cut can not bring an old counter back.
* A new server key (`enroll set` with a different Ks) resets the counters.

The server keeps a counter per device. It must never reuse a number and must never send a lower one.

### 6.4 Answers

A command that ran gets its normal answer. `unpair`, `forget_phone` and `set_viewer` answer `{"cmd":"<name>","note":"ack"}`.

A refusal is `{"cmd":"<name>","note":"unsigned","reason":"<why>"}`. The name is the inner command, or `signed` when the envelope itself failed. Nothing else happens.

| reason | meaning |
|---|---|
| `none` | the command needs a signature and had none |
| `format` | the envelope is not whole or has a wrong field |
| `no_key` | the key named by `kid` is not stored |
| `signature` | the signature is wrong |
| `replay` | the counter is not above the last one |
| `expired` | `exp` has passed (or the life is too long) |
| `role` | this key may not run this command |
| `store` | the counter could not be saved |

### 6.5 The new commands

* `{"cmd":"unpair","confirmed":true}`. Forgets the phone key and every Bluetooth bond. The link drops about 500 ms after the answer. The server key stays: the recorder is still the owner's, the phone is gone.
* `{"cmd":"forget_phone"}`. Forgets the phone key and the bonds. It can be signed by the phone itself ("forget this phone" in the app) or by the server. New segments are not sealed to that phone.
* `{"cmd":"set_viewer","pub":"<base64url, 65 bytes>"}`. Server only. Sets the phone key. The point must be on the curve.

* `{"cmd":"update_mode","target":"ble","confirmed":true,"sha256":"<64 hex>","min_version":"<x.y.z>"}`. Server only. Opens the Bluetooth update door of the CV1 and the Clip: it shows the SMP service for ten minutes. `sha256` is required. It is the SHA-256 of the signed image, from offset 0 to the end of the unprotected TLV area of the MCUboot image (not of the padded file). `min_version` is optional. It raises the version floor of the recorder. The app refuses an image whose slot hash differs from `sha256` before `image test` or `image confirm` (SMP rc 261), and an image below the floor. The answer is `{"cmd":"update_mode","note":"ack","target":"ble"}`, or `{"cmd":"update_mode","note":"refused","reason":"<r>","target":"ble"}` with `<r>` one of `recording`, `battery`, `no_usb`, `unsupported`, `need_cable`, `downgrade`, `bad_image`, `no_hash`. It opens a door only. See `docs/ota-ble.md`. The capability record has an optional `fw_floor` (the version floor, a string x.y.z, before `fw_version`). The DK1 and DK2 have no update door in the app.

Old segments sealed to a phone that is forgotten stay openable by that phone. A key can not be taken back from a phone that holds it. The server can copy the audio out and delete it.

## 7. Enrollment

Enrollment gives the recorder Ks (and Kv) and gives the server Kd. It is a set of JSON lines, one object in, one object out. They are the same on the cable and on the relay link.

```
{"enroll":"hello"}
  -> {"enrolled":true|false,"id":"<device id>","kid":"<8 hex, Kd>","proto":1,"pub":"<base64url, Kd, 65 bytes>","viewer":true|false}

{"enroll":"set","server":"<base64url Ks>","viewer":"<base64url Kv>"}      ("viewer" is optional)
  -> {"enroll":"set","ok":true,"kid":"<8 hex, Ks>"}
  -> {"enroll":"set","ok":false,"why":"locked"|"key"|"save"}
```

`set` is accepted only while the recorder is not enrolled, or while the pairing window is open (the owner held the button for 5 s; on the relay link it stays open for 3 minutes after the hold). Otherwise the answer is `locked`. So a thief with a cable can not move an enrolled recorder to a new server. A point that is not on the curve gives `key`. A failed save gives `save`, and the recorder stays as it was (not enrolled).

Two ways in:

1. Cable. The serial build (`MF_SERIAL=1`, `CONFIG_MF_ENROLL_SERIAL`) reads lines from the USB serial console. A release image has no console.
2. The pairing window. The owner holds the button for 5 s. The phone pairs (passkey, secure connections only), then sends `hello` and `set` to the relay characteristic. The phone gets `Kd` from the `hello` answer and passes it to the server. The server sends its own `Ks` through the phone or the app.

Every enrol `set` makes a new `Kd`. The recorder drops the old device key when it takes a server key from the enrolment window. The `hello` after it shows the new `kid`. The server drops the old `Kd` of that recorder and stores the new one.

Use `hello` first: the app and the server must compare `kid` with what they stored. The first `hello` after power on also makes the device key if there is none.

## 8. What the server and the app must build

Server:

1. Keep Ks (private). Make a P-256 pair per server install. Store `Kd` per device from `hello`.
2. An opener for sealed segments: parse the header (5.1), HPKE Auth decap, then for each block check MAC, GCM tag and block order (5.2). Fail closed. Use the Python reference in `tools/sec10_ref.py` and the vectors in section 12 as the test.
3. A signer: counter per device, `iat` and `exp`, the preimage in 6.1. Never reuse a counter. Persist it before sending.
4. Recognise sealed segments by the `sealed` flag in the segment list (`MF_SEGF_SEALED`, 0x40) and by the magic. Plain segments from a recorder that is not enrolled keep working.
5. Send `set_viewer` when a phone is paired and `forget_phone` or `unpair` when the owner removes it.
6. Show the refusal notes (6.4) as errors, not as retries. `replay` and `expired` mean the server's own state is wrong.

App (phone):

1. Make Kv in the secure enclave or keystore. Send its public half to the server and in `enroll set`.
2. Preview: open the V wrap (same HPKE, info `"seg-wrap-v1" || "V"`, the 16 byte plaintext is `Kseg`), then AES-GCM open each block. Do not check the MAC, the phone has no `Kmac`.
3. Sign only `read_segment` and `forget_phone` with `kid` `v`, with its own counter, `iat` 0 and `exp` 0.
4. "Forget this phone" sends a signed `forget_phone`, directly or through the server.

## 9. Key storage per board

| Board | SoC | Crypto | Where Kd lives (one row per board, one mode) |
|---|---|---|---|
| Omi CV1 | nRF5340 | CryptoCell 312 | PSA persistent key in the secure storage. The storage key comes from the hardware unique key (HUK), which a random write at first start puts in the KMU. Software can not read it. |
| ReSpeaker Clip | nRF5340 | CryptoCell 312 | The same as CV1. |
| Omi DK2, DK1 | nRF52840 | CryptoCell 310 plus Oberon | PSA persistent key in the secure storage. Seeed's UF2 bootloader can not load the hardware unique key, so the storage key is a hash of the chip's device id (FICR). That is weak: anyone who learns the chip id can compute it. The debug port lock (the app writes UICR.APPROTECT) stops a probe readout, and a probe must erase the chip, which wipes `Kd`. See `docs/firmware-modes.md`. |
| ESP32-S3 boards | ESP32-S3 | none used | Out of scope. `MF_SEAL` is off. These images are not a target of sealed audio and run unsealed. |
| native_sim | host | mbedTLS in software | Same code path, no hardware protection (tests only). |

Kconfig: `CONFIG_MF_SEAL` (default on where the SoC is nRF52 or nRF53 and the settings are on). Per board files: `boards/xiao_sense/mf.conf`, `boards/omi_cv1/mf.conf`, `boards/respeaker_clip/mf.conf`. `tools/check_release_config` fails a release image of those boards without `MF_SEAL`.

The keys and counters (160 bytes, section 2 of `core/mf_sec.h`) live in a second settings entry `texzel/sec`. They are not secret: they are public keys, counters and a time. A copy of that entry gives an attacker nothing to sign with.

The old Secure mode kept a hardware unique key on the DK1 and DK2 behind its own bootloader. It is retired. The research is at the archive tag named in `docs/archive.md`.

On the DK1 and DK2, a thief with the recorder could read `Kd` and pose as that recorder to the server's checks (a fake recorder). It still can not open any audio, because the audio keys are never kept. It can not run a protected command either, because Ks is not on the device. A new `Kd` at every enrolment (section 7) ends that.

## 10. Cost

Measured with `tests/bench_seal.c` (build with `-O2`, x86 host, OpenSSL AES-GCM) and estimated for the nRF. The estimates are marked. Nothing here is measured on hardware yet.

| Item | Host | nRF52840 at 64 MHz (estimate) |
|---|---|---|
| Per block of about 900 bytes: AES-128-GCM | small (hardware AES on the host) | about 1.4 ms (Oberon software, about 90 cycles a byte) |
| Per block: HMAC-SHA256 over about 940 bytes, portable C `mf_sha256` | 36 microseconds (38.6 ns a byte) | about 2.3 ms (about 150 cycles a byte) |
| Per block, total | 43 microseconds | about 3.7 ms for about 300 ms of audio, a duty of about 1.2% |
| Segment begin: 2 key generations and 4 ECDH (with a phone) | counted by the tests | about 6 P-256 operations. About 70 ms with CryptoCell 310. About 270 ms if it ran in Oberon software. |

Battery. A duty of 1.2% at the active CPU current (about 4 mA on the 52840 at 64 MHz with DCDC) adds about 50 microamperes on average. The recorder runs at well above 5 mA while it records (microphone, card writes, Bluetooth), so the extra is about 1% and under the 2% limit over a 60 minute capture. The begin cost is once per segment (a few seconds apart at the shortest), so 70 ms is under 0.1% of a typical segment.

Bluetooth. The size cost is 2.17% (section 5.3), under the 3% limit. Upload time grows by the same amount.

Hardware SHA-256 through PSA (CryptoCell) would cut the HMAC share to a few percent of the CPU. It is not used now because the portable code is the same on the server tests and in the sim. If the hardware check shows the duty is too high, replace `mf_hmac_*` with PSA MAC and keep the format.

The begin must not stall the microphone. At segment begin the recorder holds the audio that arrives meanwhile in its pre-roll buffer (up to 240 ms). A check on a board must confirm that no frame is lost.

## 11. What this does not do

1. A signed command that an attacker holds back is still valid until the recorder sees a later signed `iat`. The server should keep `exp` short for commands that start the microphone.
2. Up to about 240 ms of audio is in RAM unsealed and is lost on a power cut. It is also readable by someone who dumps the RAM of a running recorder. The debug port lock blocks that.
3. The nRF52840 key store is weak: the storage key is a hash of the chip id, not a key management unit like the nRF5340's KMU (section 9).
4. A phone that held Kv can keep opening old segments after it is forgotten (section 6.5).
5. The recorder does not know the server's identity beyond Ks. Whoever holds the private Ks is the owner. Lose it and the recorder must be re enrolled in the pairing window.
6. The server must check that the `kid_s` in a header is its own. A header sealed to another server key is not for it.

## 12. Test vectors

The vectors below come from `tools/sec10_ref.py --write` and are stored in `tests/sec10/vectors.txt`. One `name = hex` per line. Check a new opener with them:

1. Open `rec0` with `srv_sk` (role S) and with `view_sk` (role V), using `dev_pk` as the sender. Both must give the same `Kseg`. The server also gets `Kmac`. They must equal the first 16 and the last 32 bytes of `random48`.
2. Open `rec1` and `rec2` as blocks with `device_id`, `rec` and `seq`. The plaintext packets must equal `pkt0` to `pkt3`.
3. `stored` is the three records with the store framing. Its SHA-256 is `stored_sha256`.
4. `cmd1` (a server `capture`) and `cmd2` (a phone `read_segment`) are envelopes. Verify the signatures with `srv_pk` and `view_pk` and the preimage in 6.1.

The RFC 9180 A.3.3 check runs in `python3 tools/sec10_ref.py` and in the host test `test_hpke`.

```
# WP-SEC10 test vectors, made by tools/sec10_ref.py (python3 tools/sec10_ref.py --write). One `name = hex` per line; see docs/sec10-protocol.md.
device_id = 747a2d30303031
rec = 7
seq = 3
dev_sk = b83f3f7917c6b17d611de7218c9302029bfee6a121af71a4c702739020418812
dev_pk = 0442459eb3994058870dd8b75f1eb32e20c2f5e73eb1aecc19c4011730cfe1cb9e035d77c6bfb59a3dc50588914d85ce98045fa85ae64870712ffdaff6f774eefa
srv_sk = 3a0a44673e67a6a0cba1f4b38e6fabca4f70263f08261b8613615359fe91c748
srv_pk = 0453a6656a58b97abdf6c1ef3709f428d0c47c25d5f0954af9f32979e5b804b40aa84dfe3ef738ff6601a705cafbcfc06f2adfe7971de6f9282695e000b3b36cd0
view_sk = 6c80ea494e0cb57bbd0aef7e15495004d58ee8fdd9ff6fdd788964ea7ff3f66d
view_pk = 044d98d0ccb488b571fbe0e1ff6141580950ee6e7cd941f195f4094e6e549084580fe61469ba83a8d91e0e715e5bbd30bc402a9f9f4dd74f2860e6e4e91740ab66
eph_s_sk = f886677bf2e4bf7324a7d03a625e1be4614b1fa001833469893bcf263c359902
eph_v_sk = 9c55cf64839d52afe9937e0d637880ed4c756088b67a9ca7c8a1b3be8905f358
random48 = 103a0c7e4b2c4393db5e2672034b07cdaf6085bcefee3c1a0f9e7328a5b18575b0e6716251bab91bfe25bab865ab242e
npackets = 4
pkt0 = 000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f202122232425262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f404142434445464748494a4b4c4d4e4f505152535455565758595a5b5c5d5e5f606162636465666768696a6b6c6d6e6f707172737475767778797a7b7c7d7e7f808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9fa0a1a2a3a4a5a6a7a8a9aaabacadaeafb0b1b2b3b4b5b6b7b8b9babbbcbdbebfc0c1c2c3c4c5c6c7c8c9cacbcccdcecfd0d1d2d3d4d5d6d7d8d9dadbdcdddedfe0e1e2e3e4e5e6e7e8e9eaebecedeeeff0f1f2f3f4f5f6f7f8f9fafbfcfdfeff000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f202122232425262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f404142434445464748494a4b4c4d4e4f505152535455565758595a5b5c5d5e5f606162636465666768696a6b6c6d6e6f707172737475767778797a7b7c7d7e7f808182838485868788898a8b8c8d8e8f
pkt1 = 1d1e1f202122232425262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f404142434445464748494a4b4c4d4e4f505152535455565758595a5b5c5d5e5f606162636465666768696a6b6c6d6e6f707172737475767778797a7b7c7d7e7f808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9fa0a1a2a3a4a5a6a7a8a9aaabacadaeafb0b1b2b3b4b5b6b7b8b9babbbcbdbebfc0c1c2c3c4c5c6c7c8c9cacbcccdcecfd0d1d2d3d4d5d6d7d8d9dadbdcdddedfe0e1e2e3e4e5e6e7e8e9eaebecedeeeff0f1f2f3f4f5f6f7f8f9fafbfcfdfeff000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f202122232425262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f404142434445464748494a4b4c4d4e4f505152535455565758595a5b5c5d5e5f606162636465666768696a6b6c6d6e6f707172737475767778797a7b7c7d7e7f808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9fa0a1a2a3a4a5a6a7a8a9aaabac
pkt2 = 3a3b3c3d3e3f404142434445464748494a4b4c4d4e4f505152535455565758595a5b5c5d5e5f606162636465666768696a6b6c6d6e6f707172737475767778797a7b7c7d7e7f808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9fa0a1a2a3a4a5a6a7a8a9aaabacadaeafb0b1b2b3b4b5b6b7b8b9babbbcbdbebfc0c1c2c3c4c5c6c7c8c9cacbcccdcecfd0d1d2d3d4d5d6d7d8d9dadbdcdddedfe0e1e2e3e4e5e6e7e8e9eaebecedeeeff0f1f2f3f4f5f6f7f8f9fafbfcfdfeff000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f202122232425262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f404142434445464748494a4b4c4d4e4f505152535455565758595a5b5c5d5e5f606162636465666768696a6b6c6d6e6f707172737475767778797a7b7c7d7e7f808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9fa0a1a2a3a4a5a6a7a8a9aaabacadaeafb0b1b2b3b4b5b6b7b8b9babbbcbdbebfc0c1c2c3c4c5c6c7c8c9
pkt3 = 5758595a5b5c5d5e5f606162636465666768696a6b6c6d6e6f707172737475767778797a7b7c7d7e7f808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9fa0a1a2a3a4a5a6
nrecords = 3
rec0 = 545a533101010107747a2d30303031000000070000000360ad6c29d32367e9c682502c04bb3295f22f80d5e6972c354a3edcbe8f8bc693bf5778fe511ea16b0772af375f21bb7dd5f9743d8c4dbef12c46e240e4768e3d501dd81844e8a7ecf5cad94e620ee8e070a7e9112212d4cee0d61ca610c96fde73533cfbea9abd6067dc6805a0d7a10ea131448625a4c2dfb1cf1d81c43576964faf45fb04c8b6065b7057efe004a88335782c1b2d72f8178a280ad13c45e0e16d80f1311a39240df510666a58bab5625358ba5061e284e103b2af13abea6a36ef6c7f7bb85ec334ba670fe0740c5eba4694d9d7a86c7cda8afe6f3428fe09e45a99d32cfb2e5b77ce43a1cc2075
rec1 = 0000000002df89c0bb7a89daee689aff4417cccf3679633eca1e3f720aeeeba574a85069b4e778629cd2891867a1265f6cf97a5d4e2a857099cfc4f8981d130ee8be191da60a8e713271cbc284fd9faf6cca673bbabf161d18b9eed3a79a70dab6781c8d8fb072cb47076a5d848dd07df2b82bc338c7d2a941389909e479b5514bdbafe721d98a2ddfb4edec9aca36f803c8dd3adc15ad1ea949057179647e85459c73bccf344b387de696cd7f6d3cd00f8d483ab6b3f86f14e87ff69f0b2fef0d948f9a9062ea991183f47fcfeaa94252ea13c2c06c38c19391fafbd353fd9d90a9789fa29644510bc389d16b0f6398fcbfcc78a34fcc70fb4176a8ba4100c317f246b46e9b7caebb64a316f3226980c58c4fe12d6978ed3fbceaf12fe99f5d7fe33c25a2ae9c6ecccaf2723b1264e0ffc1a50e41e080ec8920f41895b15becb868342df4830fc072f53f9f80e29769bbba349b01bf825d30deaaaf7ef888539437704224c53c676cb0cca1c937dc5badf7611d863d4cf99a29ed0bd9a5982e9aaff9dcb8b93f2e4a919f325302d5e6d60bbf53f3ba5dec51d067dfda5f5d8e8b948fd3a1104df2191a3c8bb5af3047b9ee941ed5275dc87113ff311e375552432813b1a2270624c9e0bb2ea17a7130c6301ab8f4657a8cf69ab48239d65500c787ad7d981bcc988914a402035719bf44361030baba0e4a8fca0c896a990b8440592ba189af690b5886c63e30c4cf4b011fca290b6b867182762d527e32668f9a089875c54ef57ba8c585982f90b87fd7af4fbeb14fab34753d6e7269471d70001cd2307848d022368e76a274166b21230ac27a40f8f2673189e6d9b8d82cfd7554348505b931bdf9b85ea4a8989dcfedf27044bb1448d8bc5f595282fcb3fc7027a03384effa1e16b356445d1704a362b8caa291a42fdf10084aa541d0a4284ff85bd0bcc076e97c5b38682848f215f9dcd41d793859319470701b8fe5b75c9099fe6e49afe104aa2b7157015715164b37bf55b4acfea415bc8d34f5ba2b49478ae0a232c7e7b38753451da5addb9bec1b6c385e23961a9c136ebd8d711080ca9383e5fa2cb8c6337c61caf6b1ec046f717f80dad3f0c7f691245843c1ad03e29ef353cc024b35c804ae2c127c3b6f51753708d75eddfb8d1539c3bd9089ff921bf201bad017f1c6
rec2 = 8000000102afe184b8479f5a7c2f3d844b145a6dfd7b2794175f2c1919cb996ac240961c9fb11ba1be2972f4e8a3acbd8c530030a09e0a209798f818e8b05f94187250292e2c75316dfa41865c5caf3585e682b6b602f6daa3501ec5fa8316d90e301582927b3b3cfae030cacf3628119807b2a71bf9703e7c0726edb12effeabff69cf0c618322f2b9f1b63247b9dab310deea2ff421342430d05af2147ef368ee84f724ad953364a2d7a4e9ad6ca8b09bef48070dd0ed9724f541326f30b62ba5fc3ea5506d8bc562004ffff011603c48c89d19d4580c38de86fdea7fb48ecd09752c76cfa6773ac9b81bab81e12cc45bf608284e1cd7cc561b56600b155726121017a2e6f497ff01e0f78b9f8be42d278fe0815cbfc9c6beb50af63bfdd227bb0c4bae64f78ec8e3dd3532c2a321216b76a205e7c793e903589a9c9d9e388671dba373be4f7996ec04542e4d7443623f32513dded7ab4bf5d6b03372b76946745f278f96485bc0c71d02b6613c5cd413f80ec246fdcbe75817b00e8e1f9f74d98164f384509ca043bda850ab79aebecce1a0022d68e655543c3d1e2a3d1c5ffe075794b4798a6e3ab710cda5ea66e45d653a2b34aec5b32fef0d8dee2450b526733ba2b3be8d9f089b96e87e253a4f4b30cfadd9cebbdd2f8d36627f01c671d776addc233e53a50bb7763519c51abbcea48961018639dc6d42ab110c925c0466e5e4f96064aac1e
stored = 05010000545a533101010107747a2d30303031000000070000000360ad6c29d32367e9c682502c04bb3295f22f80d5e6972c354a3edcbe8f8bc693bf5778fe511ea16b0772af375f21bb7dd5f9743d8c4dbef12c46e240e4768e3d501dd81844e8a7ecf5cad94e620ee8e070a7e9112212d4cee0d61ca610c96fde73533cfbea9abd6067dc6805a0d7a10ea131448625a4c2dfb1cf1d81c43576964faf45fb04c8b6065b7057efe004a88335782c1b2d72f8178a280ad13c45e0e16d80f1311a39240df510666a58bab5625358ba5061e284e103b2af13abea6a36ef6c7f7bb85ec334ba670fe0740c5eba4694d9d7a86c7cda8afe6f3428fe09e45a99d32cfb2e5b77ce43a1cc2075490301000000000002df89c0bb7a89daee689aff4417cccf3679633eca1e3f720aeeeba574a85069b4e778629cd2891867a1265f6cf97a5d4e2a857099cfc4f8981d130ee8be191da60a8e713271cbc284fd9faf6cca673bbabf161d18b9eed3a79a70dab6781c8d8fb072cb47076a5d848dd07df2b82bc338c7d2a941389909e479b5514bdbafe721d98a2ddfb4edec9aca36f803c8dd3adc15ad1ea949057179647e85459c73bccf344b387de696cd7f6d3cd00f8d483ab6b3f86f14e87ff69f0b2fef0d948f9a9062ea991183f47fcfeaa94252ea13c2c06c38c19391fafbd353fd9d90a9789fa29644510bc389d16b0f6398fcbfcc78a34fcc70fb4176a8ba4100c317f246b46e9b7caebb64a316f3226980c58c4fe12d6978ed3fbceaf12fe99f5d7fe33c25a2ae9c6ecccaf2723b1264e0ffc1a50e41e080ec8920f41895b15becb868342df4830fc072f53f9f80e29769bbba349b01bf825d30deaaaf7ef888539437704224c53c676cb0cca1c937dc5badf7611d863d4cf99a29ed0bd9a5982e9aaff9dcb8b93f2e4a919f325302d5e6d60bbf53f3ba5dec51d067dfda5f5d8e8b948fd3a1104df2191a3c8bb5af3047b9ee941ed5275dc87113ff311e375552432813b1a2270624c9e0bb2ea17a7130c6301ab8f4657a8cf69ab48239d65500c787ad7d981bcc988914a402035719bf44361030baba0e4a8fca0c896a990b8440592ba189af690b5886c63e30c4cf4b011fca290b6b867182762d527e32668f9a089875c54ef57ba8c585982f90b87fd7af4fbeb14fab34753d6e7269471d70001cd2307848d022368e76a274166b21230ac27a40f8f2673189e6d9b8d82cfd7554348505b931bdf9b85ea4a8989dcfedf27044bb1448d8bc5f595282fcb3fc7027a03384effa1e16b356445d1704a362b8caa291a42fdf10084aa541d0a4284ff85bd0bcc076e97c5b38682848f215f9dcd41d793859319470701b8fe5b75c9099fe6e49afe104aa2b7157015715164b37bf55b4acfea415bc8d34f5ba2b49478ae0a232c7e7b38753451da5addb9bec1b6c385e23961a9c136ebd8d711080ca9383e5fa2cb8c6337c61caf6b1ec046f717f80dad3f0c7f691245843c1ad03e29ef353cc024b35c804ae2c127c3b6f51753708d75eddfb8d1539c3bd9089ff921bf201bad017f1c6090202008000000102afe184b8479f5a7c2f3d844b145a6dfd7b2794175f2c1919cb996ac240961c9fb11ba1be2972f4e8a3acbd8c530030a09e0a209798f818e8b05f94187250292e2c75316dfa41865c5caf3585e682b6b602f6daa3501ec5fa8316d90e301582927b3b3cfae030cacf3628119807b2a71bf9703e7c0726edb12effeabff69cf0c618322f2b9f1b63247b9dab310deea2ff421342430d05af2147ef368ee84f724ad953364a2d7a4e9ad6ca8b09bef48070dd0ed9724f541326f30b62ba5fc3ea5506d8bc562004ffff011603c48c89d19d4580c38de86fdea7fb48ecd09752c76cfa6773ac9b81bab81e12cc45bf608284e1cd7cc561b56600b155726121017a2e6f497ff01e0f78b9f8be42d278fe0815cbfc9c6beb50af63bfdd227bb0c4bae64f78ec8e3dd3532c2a321216b76a205e7c793e903589a9c9d9e388671dba373be4f7996ec04542e4d7443623f32513dded7ab4bf5d6b03372b76946745f278f96485bc0c71d02b6613c5cd413f80ec246fdcbe75817b00e8e1f9f74d98164f384509ca043bda850ab79aebecce1a0022d68e655543c3d1e2a3d1c5ffe075794b4798a6e3ab710cda5ea66e45d653a2b34aec5b32fef0d8dee2450b526733ba2b3be8d9f089b96e87e253a4f4b30cfadd9cebbdd2f8d36627f01c671d776addc233e53a50bb7763519c51abbcea48961018639dc6d42ab110c925c0466e5e4f96064aac1e
stored_sha256 = a6d272448af873b9b2960432b646f87a454210fdd3d07b43da63ce7c51f2c6de
cmd1_m = 7b22636d64223a2263617074757265222c226d61785f73223a333630302c226f6e223a747275652c227265636f7264696e675f6964223a227239227d
cmd1_ctr = 5
cmd1_iat = 1800000000
cmd1_exp = 1800000300
cmd1 = 7b22636d64223a227369676e6564222c22637472223a352c22657870223a313830303030303330302c22696174223a313830303030303030302c226b6964223a2273222c226d223a7b22636d64223a2263617074757265222c226d61785f73223a333630302c226f6e223a747275652c227265636f7264696e675f6964223a227239227d2c22736967223a22704e446c7537776f6c623861696e5274614e6f707a654e76455a65687854634d424a79794779417a4f6d536b532d42696f7744426d6f3137443634446a5f6745414d35565350335f372d6c4c4a42756a3947356c7241227d
cmd2_m = 7b22636d64223a22726561645f7365676d656e74222c226368756e6b223a3234302c226c656e677468223a343039362c226f6666736574223a302c227265636f7264696e675f6964223a227237222c22736571223a332c22746167223a317d
cmd2_ctr = 2
cmd2 = 7b22636d64223a227369676e6564222c22637472223a322c226b6964223a2276222c226d223a7b22636d64223a22726561645f7365676d656e74222c226368756e6b223a3234302c226c656e677468223a343039362c226f6666736574223a302c227265636f7264696e675f6964223a227237222c22736571223a332c22746167223a317d2c22736967223a224d366b6573694371653537524f49435f425142742d704c337075365065546f704b6c4f41324948755744735439717a396d4c375a59504d6a65525555325648552d7a415f765633355562386d705f596d756763755767227d
```

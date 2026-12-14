#!/usr/bin/env python3
"""Reference in Python of sealed audio: what the server and the app do with a sealed segment and with a signed command.

It is written from RFC 9180 and docs/sec10-protocol.md, not from the C code, so that it checks the C code. The server's "open and check" and the app's
preview can start from the functions here (open_segment, sign_command). Needs the `cryptography` package.

    python3 tools/sec10_ref.py            check: the RFC 9180 vector, and tests/sec10/vectors.txt against a fresh build of it
    python3 tools/sec10_ref.py --write    write tests/sec10/vectors.txt (do this only when the format changes, and update the document)
"""
import hashlib
import hmac
import os
import struct
import sys

try:
    from cryptography.hazmat.primitives import hashes, serialization
except ImportError:                       # the check is skipped, not failed, on a machine without the package (ctest: SKIP_RETURN_CODE 77)
    print("sec10_ref: the cryptography package is not installed", file=sys.stderr)
    sys.exit(77)
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.hazmat.primitives.asymmetric.utils import decode_dss_signature
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
import base64

CURVE = ec.SECP256R1()
ORDER = 0xFFFFFFFF00000000FFFFFFFFFFFFFFFFBCE6FAADA7179E84F3B9CAC2FC632551

BLOCK_PT = 960              # plaintext bytes in a block, at most
MAX_NPK = 255
FINAL = 0x80000000
INFO_PREFIX = b"seg-wrap-v1"
CMD_TAG = b"cmd-sig-v1"
MAC_TAG = b"TZM1"


# ---------------------------------------------------------------- the primitives
def b64u(b):
    return base64.urlsafe_b64encode(b).rstrip(b"=").decode()


def unb64u(s):
    return base64.urlsafe_b64decode(s + "=" * (-len(s) % 4))


def hkdf_extract(salt, ikm):
    return hmac.new(salt or bytes(32), ikm, hashlib.sha256).digest()


def hkdf_expand(prk, info, length):
    out, t, i = b"", b"", 1
    while len(out) < length:
        t = hmac.new(prk, t + info + bytes([i]), hashlib.sha256).digest()
        out += t
        i += 1
    return out[:length]


def labeled_extract(suite, salt, label, ikm):
    return hkdf_extract(salt, b"HPKE-v1" + suite + label + ikm)


def labeled_expand(suite, prk, label, info, length):
    return hkdf_expand(prk, struct.pack(">H", length) + b"HPKE-v1" + suite + label + info, length)


KEM_SUITE = b"KEM" + struct.pack(">H", 0x0010)
HPKE_SUITE = b"HPKE" + struct.pack(">HHH", 0x0010, 0x0001, 0x0001)


def key_from(sk_int):
    return ec.derive_private_key(sk_int, CURVE)


def point(key):
    return key.public_key().public_bytes(serialization.Encoding.X962, serialization.PublicFormat.UncompressedPoint)


def pub_of(sk_int):
    return point(key_from(sk_int))


def dh(sk_int, peer):
    return key_from(sk_int).exchange(ec.ECDH(), ec.EllipticCurvePublicKey.from_encoded_point(CURVE, peer))


def kem_shared(dh1, dh2, enc, pk_r, pk_s):
    prk = labeled_extract(KEM_SUITE, b"", b"eae_prk", dh1 + dh2)
    return labeled_expand(KEM_SUITE, prk, b"shared_secret", enc + pk_r + pk_s, 32)


def key_schedule(shared, info):
    ksc = b"\x02" + labeled_extract(HPKE_SUITE, b"", b"psk_id_hash", b"") + labeled_extract(HPKE_SUITE, b"", b"info_hash", info)
    secret = labeled_extract(HPKE_SUITE, shared, b"secret", b"")
    return labeled_expand(HPKE_SUITE, secret, b"key", ksc, 16), labeled_expand(HPKE_SUITE, secret, b"base_nonce", ksc, 12)


def hpke_seal_auth(sk_e, sk_s, pk_s, pk_r, info, aad, pt):
    """RFC 9180 SealAuth, single shot. Returns (enc, ct||tag)."""
    enc = pub_of(sk_e)
    shared = kem_shared(dh(sk_e, pk_r), dh(sk_s, pk_r), enc, pk_r, pk_s)
    key, nonce = key_schedule(shared, info)
    return enc, AESGCM(key).encrypt(nonce, pt, aad)


def hpke_open_auth(enc, sk_r, pk_r, pk_s, info, aad, ct):
    shared = kem_shared(dh(sk_r, enc), dh(sk_r, pk_s), enc, pk_r, pk_s)
    key, nonce = key_schedule(shared, info)
    return AESGCM(key).decrypt(nonce, ct, aad)


def kid(pub):
    return hashlib.sha256(pub).digest()[:4]


# ---------------------------------------------------------------- a sealed segment
def seal_segment(device_id, rec, seq, sk_dev, pk_server, pk_viewer, kseg, kmac, eph, packets):
    """The records of one sealed segment, the way the recorder writes them: the header, then the blocks. `eph` are the ephemeral private keys
    (server wrap first, then the phone's). `packets` are the Opus packets."""
    did = device_id.encode()
    pk_dev = pub_of(sk_dev)
    flags = 1 if pk_viewer else 0
    hdr = b"TZS1" + bytes([1, 1, flags, len(did)]) + did + struct.pack(">II", rec, seq) + kid(pk_dev) + kid(pk_server) + (kid(pk_viewer) if pk_viewer else bytes(4))
    ctx = hdr
    enc_s, ct_s = hpke_seal_auth(eph[0], sk_dev, pk_dev, pk_server, INFO_PREFIX + b"S", ctx, kseg + kmac)
    hdr += enc_s + ct_s
    if pk_viewer:
        enc_v, ct_v = hpke_seal_auth(eph[1], sk_dev, pk_dev, pk_viewer, INFO_PREFIX + b"V", ctx, kseg)
        hdr += enc_v + ct_v
    ids = bytes([len(did)]) + did + struct.pack(">II", rec, seq)
    records, idx, pt, npk = [hdr], 0, b"", 0

    def block(final):
        nonlocal idx, pt, npk
        head = struct.pack(">IB", idx | (FINAL if final else 0), npk)
        aad = ids + head
        ct = AESGCM(kseg).encrypt(bytes(8) + struct.pack(">I", idx), pt, aad)     # ciphertext || tag
        mac = hmac.new(kmac, MAC_TAG + aad + ct, hashlib.sha256).digest()[:16]
        records.append(head + ct + mac)
        idx += 1
        pt, npk = b"", 0

    for p in packets:
        if len(p) == 0 or len(p) + 2 > BLOCK_PT:
            raise ValueError("a packet that fits no block")
        if len(pt) + 2 + len(p) > BLOCK_PT or npk == MAX_NPK:
            block(False)
        pt += struct.pack(">H", len(p)) + p
        npk += 1
    block(True)
    return records


def open_segment(records, role, sk_recipient, pk_dev):
    """What the server (role 'S') or the phone (role 'V') does. Returns the Opus packets, or raises ValueError (the server's `sealed_bad`)."""
    hdr = records[0]
    if hdr[:4] != b"TZS1" or hdr[4] != 1 or hdr[5] != 1:
        raise ValueError("header")
    n = hdr[7]
    did = hdr[8:8 + n]
    ctx_len = 8 + n + 8 + 12
    ctx = hdr[:ctx_len]
    pk_r = pub_of(sk_recipient)
    if role == "S":
        o, plen = ctx_len, 48
    else:
        if not hdr[6] & 1:
            raise ValueError("no wrap for the phone")
        o, plen = ctx_len + 65 + 48 + 16, 16
    enc = hdr[o:o + 65]
    ct = hdr[o + 65:o + 65 + plen + 16]
    try:
        pt = hpke_open_auth(enc, sk_recipient, pk_r, pk_dev, INFO_PREFIX + role.encode(), ctx, ct)
    except Exception as e:
        raise ValueError("wrap") from e
    kseg, kmac = pt[:16], (pt[16:] if role == "S" else None)
    ids = hdr[7:8] + did + hdr[8 + n:16 + n]
    out, want, last = [], 0, False
    for r in records[1:]:
        if last:
            raise ValueError("data after the last block")
        w, npk = struct.unpack(">IB", r[:5])
        idx = w & 0x7FFFFFFF
        if idx != want:
            raise ValueError("gap or replay")
        body, tag, mac = r[5:-32], r[-32:-16], r[-16:]
        aad = ids + r[:5]
        if kmac is not None:
            good = hmac.new(kmac, MAC_TAG + aad + body + tag, hashlib.sha256).digest()[:16]
            if not hmac.compare_digest(good, mac):
                raise ValueError("mac")
        try:
            pt = AESGCM(kseg).decrypt(bytes(8) + struct.pack(">I", idx), body + tag, aad)
        except Exception as e:
            raise ValueError("tag") from e
        got = 0
        while pt:
            (ln,) = struct.unpack(">H", pt[:2])
            out.append(pt[2:2 + ln])
            pt = pt[2 + ln:]
            got += 1
        if got != npk:
            raise ValueError("packet count")
        want += 1
        last = bool(w & FINAL)
    return out, last


def store_frame(records):
    """The bytes the relay reads: each record behind the store's 4 byte header (length, counter, little endian)."""
    return b"".join(struct.pack("<HH", len(r), i & 0xFFFF) + r for i, r in enumerate(records))


# ---------------------------------------------------------------- a signed command
def sign_command(sk, role, device_id, ctr, iat, exp, m):
    """The envelope the server (role 's') or the phone ('v') sends. `m` is the command text, bytes, exactly as it is to be sent."""
    did = device_id.encode()
    pre = CMD_TAG + b"\x00" + role.encode() + bytes([len(did)]) + did + struct.pack(">QQQ", ctr, iat, exp) + m
    der = key_from(sk).sign(pre, ec.ECDSA(hashes.SHA256(), deterministic_signing=True))
    r, s = decode_dss_signature(der)
    sig = r.to_bytes(32, "big") + s.to_bytes(32, "big")
    parts = ['"cmd":"signed"', '"ctr":%d' % ctr]
    if role == "s":
        parts += ['"exp":%d' % exp, '"iat":%d' % iat]
    parts += ['"kid":"%s"' % role, '"m":%s' % m.decode(), '"sig":"%s"' % b64u(sig)]
    return ("{" + ",".join(parts) + "}").encode()


# ---------------------------------------------------------------- the vectors
def sk_of(label):
    return int.from_bytes(hashlib.sha256(b"sec10 vector " + label.encode()).digest(), "big") % (ORDER - 1) + 1


def build():
    v = {}
    sk_dev, sk_srv, sk_view, e_s, e_v = (sk_of(x) for x in ("device", "server", "phone", "eph server", "eph phone"))
    kseg = hashlib.sha256(b"sec10 vector kseg").digest()[:16]
    kmac = hashlib.sha256(b"sec10 vector kmac").digest()
    device_id = "tz-0001"
    rec, seq = 7, 3
    packets = [bytes((i * 29 + j) & 0xFF for j in range(n)) for i, n in enumerate((400, 400, 400, 80))]
    records = seal_segment(device_id, rec, seq, sk_dev, pub_of(sk_srv), pub_of(sk_view), kseg, kmac, [e_s, e_v], packets)
    v["device_id"] = device_id.encode().hex()
    v["rec"] = "%d" % rec
    v["seq"] = "%d" % seq
    for name, sk in (("dev", sk_dev), ("srv", sk_srv), ("view", sk_view)):
        v[name + "_sk"] = sk.to_bytes(32, "big").hex()
        v[name + "_pk"] = pub_of(sk).hex()
    v["eph_s_sk"] = e_s.to_bytes(32, "big").hex()
    v["eph_v_sk"] = e_v.to_bytes(32, "big").hex()
    v["random48"] = (kseg + kmac).hex()
    v["npackets"] = "%d" % len(packets)
    for i, p in enumerate(packets):
        v["pkt%d" % i] = p.hex()
    v["nrecords"] = "%d" % len(records)
    for i, r in enumerate(records):
        v["rec%d" % i] = r.hex()
    v["stored"] = store_frame(records).hex()
    v["stored_sha256"] = hashlib.sha256(store_frame(records)).hexdigest()
    # a server signed capture start, and a phone signed download
    m1 = b'{"cmd":"capture","max_s":3600,"on":true,"recording_id":"r9"}'
    v["cmd1_m"] = m1.hex()
    v["cmd1_ctr"], v["cmd1_iat"], v["cmd1_exp"] = "5", "1800000000", "1800000300"
    v["cmd1"] = sign_command(sk_srv, "s", device_id, 5, 1800000000, 1800000300, m1).hex()
    m2 = b'{"cmd":"read_segment","chunk":240,"length":4096,"offset":0,"recording_id":"r7","seq":3,"tag":1}'
    v["cmd2_m"] = m2.hex()
    v["cmd2_ctr"] = "2"
    v["cmd2"] = sign_command(sk_view, "v", device_id, 2, 0, 0, m2).hex()
    return v


RFC_A33 = dict(
    sk_e="6b8de0873aed0c1b2d09b8c7ed54cbf24fdf1dfc7a47fa501f918810642d7b91",
    sk_s="1120ac99fb1fccc1e8230502d245719d1b217fe20505c7648795139d177f0de9",
    sk_r="d929ab4be2e59f6954d6bedd93e638f02d4046cef21115b00cdda2acb2a4440e",
    info="4f6465206f6e2061204772656369616e2055726e",
    pt="4265617574792069732074727574682c20747275746820626561757479",
    aad="436f756e742d30",
    enc="042224f3ea800f7ec55c03f29fc9865f6ee27004f818fcbdc6dc68932c1e52e15b79e264a98f2c535ef06745f3d308624414153b22c7332bc1e691cb4af4d53454",
    ct="82ffc8c44760db691a07c5627e5fc2c08e7a86979ee79b494a17cc3405446ac2bdb8f265db4a099ed3289ffe19",
)


def check_rfc():
    r = {k: bytes.fromhex(x) for k, x in RFC_A33.items()}
    sk_e, sk_s, sk_r = (int.from_bytes(r[k], "big") for k in ("sk_e", "sk_s", "sk_r"))
    enc, ct = hpke_seal_auth(sk_e, sk_s, pub_of(sk_s), pub_of(sk_r), r["info"], r["aad"], r["pt"])
    assert enc == r["enc"], "RFC 9180 A.3.3: enc"
    assert ct == r["ct"], "RFC 9180 A.3.3: ct"
    assert hpke_open_auth(enc, sk_r, pub_of(sk_r), pub_of(sk_s), r["info"], r["aad"], ct) == r["pt"]


PATH = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tests", "sec10", "vectors.txt")
HEAD = "# WP-SEC10 test vectors, made by tools/sec10_ref.py (python3 tools/sec10_ref.py --write). One `name = hex` per line; see docs/sec10-protocol.md.\n"


def text(v):
    return HEAD + "".join("%s = %s\n" % (k, x) for k, x in v.items())


def read(path=PATH):
    v = {}
    for line in open(path):
        if line.strip() and not line.startswith("#"):
            k, x = line.split("=", 1)
            v[k.strip()] = x.strip()
    return v


def check_vectors(v):
    """The vectors open: the server and the phone both get the packets back, the phone cannot make a block the server takes, a changed byte is refused."""
    did = bytes.fromhex(v["device_id"]).decode()
    n = int(v["nrecords"])
    records = [bytes.fromhex(v["rec%d" % i]) for i in range(n)]
    packets = [bytes.fromhex(v["pkt%d" % i]) for i in range(int(v["npackets"]))]
    sk = {k: int(v[k + "_sk"], 16) for k in ("dev", "srv", "view")}
    pk_dev = pub_of(sk["dev"])
    for role, who in (("S", "srv"), ("V", "view")):
        got, last = open_segment(records, role, sk[who], pk_dev)
        assert got == packets and last, "the %s opens the segment" % who
    bad = list(records)
    bad[1] = bytes([bad[1][5] ^ 1]).join([bad[1][:5], bad[1][6:]])
    try:
        open_segment(bad, "S", sk["srv"], pk_dev)
        raise AssertionError("a changed block was accepted")
    except ValueError:
        pass
    # a phone that holds Kseg and rewrites a block: the phone's own check passes, the server's refuses it
    hdr = records[0]
    kseg = bytes.fromhex(v["random48"])[:16]
    ids = hdr[7:8] + hdr[8:8 + hdr[7]] + hdr[8 + hdr[7]:16 + hdr[7]]
    head = records[1][:5]
    forged_ct = AESGCM(kseg).encrypt(bytes(8) + struct.pack(">I", 0), b"\x00\x01x", ids + head)
    forged = head + forged_ct + bytes(16)
    forged = records[:1] + [forged] + records[2:]
    try:
        open_segment(forged, "S", sk["srv"], pk_dev)
        raise AssertionError("a block made with the phone's key was accepted by the server")
    except ValueError:
        pass


def main(argv):
    check_rfc()
    v = build()
    check_vectors(v)
    if "--write" in argv:
        open(PATH, "w").write(text(v))
        print("wrote", os.path.normpath(PATH))
        return 0
    if read() != v:
        print("tests/sec10/vectors.txt is not what tools/sec10_ref.py makes now; run it with --write after changing the format", file=sys.stderr)
        return 1
    print("sec10_ref: RFC 9180 A.3.3 ok, %d vectors ok" % len(v))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

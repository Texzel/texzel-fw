import unittest

from fielddiag.bundle import make_bundle, verify_bundle
from fielddiag.parser import parse_bundle

from .helpers import CREATED, DEVICE_ID, HEXID, MAC, PEER_MAC, hostile_records

TESTER = "0f" * 16
SECRETS = [DEVICE_ID, DEVICE_ID.lower(), MAC, MAC.lower(), PEER_MAC, HEXID, "device_id", "relay_id",
           "Alice", "alice", "position", "extra_secret"]


class Privacy(unittest.TestCase):
    def assert_clean(self, text):
        for s in SECRETS:
            self.assertNotIn(s, text, s)
        self.assertEqual(verify_bundle(text), [])

    def test_default_bundle_has_no_identifiers_and_no_clips(self):
        text = make_bundle(hostile_records(clips=False), TESTER, CREATED)
        self.assert_clean(text)
        self.assertNotIn("b64", text)
        self.assertNotIn('"k":"clip"', text)
        self.assertNotIn("QUJD", text)

    def test_keep_clips_is_ignored_when_the_header_says_no(self):
        text = make_bundle(hostile_records(clips=False), TESTER, CREATED, keep_clips=True)
        self.assert_clean(text)
        self.assertNotIn('"k":"clip"', text)
        self.assertNotIn("b64", text)

    def test_clips_dropped_by_default_even_when_the_header_allows_them(self):
        text = make_bundle(hostile_records(clips=True), TESTER, CREATED)
        self.assert_clean(text)
        self.assertNotIn("b64", text)
        self.assertEqual(parse_bundle(text).manifest["opt"], {"clips": False})

    def test_opted_in_clip_survives_and_identifiers_do_not(self):
        text = make_bundle(hostile_records(clips=True), TESTER, CREATED, keep_clips=True)
        self.assert_clean(text)
        b = parse_bundle(text)
        clips = [r for r in b.records if r["k"] == "clip"]
        self.assertEqual(len(clips), 1)
        self.assertEqual(clips[0]["b64"], "QUJDREVGR0g=")
        self.assertEqual(b.manifest["opt"], {"clips": True})

    def test_text_fields_keep_their_words(self):
        b = parse_bundle(make_bundle(hostile_records(), TESTER, CREATED))
        note = next(r for r in b.records if r["k"] == "note" and r["text"].startswith("seen at"))
        self.assertTrue(note["text"].startswith("seen at [removed] with id [removed]"))
        self.assertEqual(list(note), ["k", "text"])

    def test_source_keeps_only_schema_fields(self):
        src = parse_bundle(make_bundle(hostile_records(), TESTER, CREATED)).manifest["source"]
        self.assertNotIn("extra_secret", src)
        self.assertNotIn("device_id", src["caps"])
        self.assertNotIn("name", src["caps"])
        self.assertEqual(src["caps"]["board"], "xiao_sense")


if __name__ == "__main__":
    unittest.main()

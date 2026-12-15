# Check the expected behaviour of admission. Bench margin note from Sacha.
from pathlib import Path
import hashlib
import hmac
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "targets/H01/AetherDashboardApp/python"))
from admission import Authority, CHALLENGE_S, Provision


MAC = bytes.fromhex("021122334455")
SECRET = bytes(range(32))


def node_tag(purpose, transcript, secret=SECRET):
    return hmac.new(secret, b"ELEC520 admission v1\0" + purpose + transcript, hashlib.sha256).digest()


class Admission(unittest.TestCase):
    def setUp(self):
        self.now = 100
        self.authority = Authority({257: Provision(MAC, SECRET)}, lambda: self.now)

    def test_binary_exchange_and_malformed_record(self):
        hello = b"\x01" + struct.pack(">HQQ", 257, 3, 4)
        self.assertIsNone(self.authority.handle(MAC, hello[:-1]))
        challenge = self.authority.handle(MAC, hello)
        self.assertEqual((len(challenge), challenge[0]), (73, 2))
        transcript = challenge[1:41]
        self.assertEqual(challenge[41:], node_tag(b"C", transcript))
        proof = b"\x03" + transcript + node_tag(b"P", transcript)
        self.assertIsNone(self.authority.handle(MAC, proof + b"\0"))
        self.assertEqual(self.authority.handle(MAC, proof), b"\x04" + transcript + node_tag(b"G", transcript))
        self.assertIsNone(self.authority.handle(MAC, proof))

    def test_authenticated_challenge_proof_grant_and_replay(self):
        challenge = self.authority.challenge(257, MAC, 3, 4)
        self.assertEqual(len(challenge.transcript), 40)
        self.assertEqual(struct.unpack(">H6sQQ", challenge.transcript[:24]), (257, MAC, 3, 4))
        self.assertEqual(challenge.tag, node_tag(b"C", challenge.transcript))
        self.assertEqual(challenge, self.authority.challenge(257, MAC, 3, 4))
        self.assertIsNone(self.authority.challenge(257, MAC, 3, 5))
        proof = node_tag(b"P", challenge.transcript)
        self.assertEqual(self.authority.finish(MAC, challenge.transcript, proof),
                         node_tag(b"G", challenge.transcript))
        self.assertIsNone(self.authority.finish(MAC, challenge.transcript, proof))

    def test_wrong_tag_spoof_and_bad_length_leave_valid_challenge(self):
        spoof = bytes.fromhex("021122334456")
        self.assertIsNone(self.authority.challenge(257, spoof, 3, 4))
        self.assertIsNone(self.authority.challenge(258, MAC, 3, 4))
        challenge = self.authority.challenge(257, MAC, 3, 4)
        transcript = challenge.transcript
        self.assertIsNone(self.authority.finish(MAC, transcript, node_tag(b"C", transcript)))
        self.assertIsNone(self.authority.finish(MAC, transcript, node_tag(b"P", transcript, bytes(32))))
        self.assertIsNone(self.authority.finish(MAC, transcript[:-1], node_tag(b"P", transcript)))
        self.assertIsNone(self.authority.finish(spoof, transcript, node_tag(b"P", transcript)))
        self.assertIsNotNone(self.authority.finish(MAC, transcript, node_tag(b"P", transcript)))

    def test_expiry_and_revocation_require_fresh_challenge(self):
        first = self.authority.challenge(257, MAC, 3, 4).transcript
        self.now += CHALLENGE_S
        self.assertIsNone(self.authority.finish(MAC, first, node_tag(b"P", first)))
        second = self.authority.challenge(257, MAC, 3, 5).transcript
        self.assertNotEqual(first[-16:], second[-16:])
        self.authority.set_blocked({257})
        self.assertIsNone(self.authority.finish(MAC, second, node_tag(b"P", second)))
        self.assertIsNone(self.authority.challenge(257, MAC, 3, 6))
        self.authority.set_blocked(set())
        self.assertIsNotNone(self.authority.challenge(257, MAC, 3, 6))


if __name__ == "__main__":
    unittest.main()

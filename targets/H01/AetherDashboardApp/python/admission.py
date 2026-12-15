# Track which devices can join and how their identities are recognised. Bench margin note from Jamie.
"""H01 admission authority for individually provisioned room nodes."""

from dataclasses import dataclass
from hashlib import sha256
import hmac
import json
import secrets
import struct
import time


DOMAIN = b"ELEC520 admission v1\0"
TRANSCRIPT = struct.Struct(">H6sQQ16s")
HELLO = struct.Struct(">HQQ")
ROOM_IDS = frozenset({257, 258, 259, 260, 261})
CHALLENGE_S = 30


@dataclass(frozen=True)
class Provision:
    mac: bytes
    secret: bytes


@dataclass(frozen=True)
class Challenge:
    transcript: bytes
    tag: bytes


def _tag(secret, purpose, transcript):
    return hmac.digest(secret, DOMAIN + purpose + transcript, sha256)


def load_authority(path):
    with open(path, encoding="utf-8") as roster_file:
        raw = roster_file.read(4097)
    if len(raw) > 4096:
        raise ValueError("roster exceeds size limit")
    roster = json.loads(raw)
    if not isinstance(roster, dict):
        raise ValueError("roster must be an object")
    entries = {}
    for node, entry in roster.items():
        identity = int(node)
        if str(identity) != node:
            raise ValueError("node IDs must use canonical decimal strings")
        entries[identity] = Provision(bytes.fromhex(entry["mac"]), bytes.fromhex(entry["secret"]))
    return Authority(entries)


class Authority:
    """Call from one owner task. Register secrets offline through USB provisioning."""

    def __init__(self, roster, clock=time.monotonic):
        roster = dict(roster)
        if (any(node not in ROOM_IDS or not isinstance(entry.mac, bytes) or len(entry.mac) != 6
                or entry.mac[0] & 1 or entry.mac == bytes(6)
                or not isinstance(entry.secret, bytes) or len(entry.secret) != 32 or not any(entry.secret)
                for node, entry in roster.items())
                or len({entry.mac for entry in roster.values()}) != len(roster)
                or len({entry.secret for entry in roster.values()}) != len(roster)):
            raise ValueError("invalid or reused room provisioning")
        self._roster = roster
        self._clock = clock
        self._pending = {}
        self._blocked = set()
        self._failed = {}

    def set_blocked(self, nodes):
        self._blocked = set(nodes)
        for node in self._blocked:
            self._pending.pop(node, None)

    def provisioned(self, node):
        return node in self._roster

    def matches(self, node, mac):
        return self.provisioned(node) and self._roster[node].mac == mac

    def cancel_challenge(self, node):
        self._pending.pop(node, None)

    def handle(self, received_mac, record, on_failed_proof=None):
        """Return the record for the trusted relay to route back to received_mac."""
        if len(record) == 1 + HELLO.size and record[0] == 1:
            node, boot, request = HELLO.unpack_from(record, 1)
            challenge = self.challenge(node, received_mac, boot, request)
            if challenge is not None:
                return b"\x02" + challenge.transcript + challenge.tag
        if len(record) == 1 + TRANSCRIPT.size + 32 and record[0] == 3:
            transcript = record[1:1 + TRANSCRIPT.size]
            grant = self.finish(received_mac, transcript, record[1 + TRANSCRIPT.size:], on_failed_proof)
            if grant is not None:
                return b"\x04" + transcript + grant
        return None

    def challenge(self, node, received_mac, boot, request):
        entry = self._roster.get(node)
        if (entry is None or node in self._blocked or received_mac != entry.mac
                or type(boot) is not int or type(request) is not int
                or not 0 < boot < 2**64 or not 0 < request < 2**64):
            return None
        now = self._clock()
        pending = self._pending.get(node)
        if pending is not None and now < pending[0]:
            existing = pending[1]
            if TRANSCRIPT.unpack(existing.transcript)[2:4] == (boot, request):
                return existing
            return None
        transcript = TRANSCRIPT.pack(node, received_mac, boot, request, secrets.token_bytes(16))
        challenge = Challenge(transcript, _tag(entry.secret, b"C", transcript))
        self._pending[node] = (now + CHALLENGE_S, challenge)
        return challenge

    def finish(self, received_mac, transcript, proof, on_failed_proof=None):
        if len(transcript) != TRANSCRIPT.size or len(proof) != 32:
            return None
        node, mac, _, _, _ = TRANSCRIPT.unpack(transcript)
        pending = self._pending.get(node)
        if (pending is None or node in self._blocked or received_mac != mac
                or self._clock() >= pending[0] or transcript != pending[1].transcript):
            return None
        secret = self._roster[node].secret
        if not hmac.compare_digest(proof, _tag(secret, b"P", transcript)):
            if on_failed_proof is not None and self._failed.get(node) != transcript:
                on_failed_proof(node)
                self._failed[node] = transcript
            return None
        del self._pending[node]
        return _tag(secret, b"G", transcript)

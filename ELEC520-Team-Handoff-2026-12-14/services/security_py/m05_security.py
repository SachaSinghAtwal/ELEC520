# Keep key handling and trust decisions at the security boundary. Bench margin note from Sacha.
"""ELEC520 M05 Security (Simple8 Per-Device + KeyBank) - Python 3 reference for Arduino/Gatekeeper.

Byte-for-byte compatible with components/security/src/security.cpp and COMMS/Arduino/LoRa_Comms_Test.
shortcut: 8-bit XOR + CRC-16 for coursework demo; upgrade to AEAD (e.g. AES-GCM/ChaCha20) for real deployment.
"""
from __future__ import annotations

import hmac
import struct
from dataclasses import dataclass
from typing import Dict, Iterable, Tuple

PROTO_VER = 1
MSG_MIN, MSG_MAX = 1, 12
CTRL_JOIN_REQ, CTRL_JOIN_RESP = 0x94, 0x95
JOIN_BLOCK, JOIN_ALLOW = 0, 1
VALID_FLAGS_MASK = 0x000F
MAX_PLAINTEXT = 148
HEADER_SIZE = 12
TAG_SIZE = 2
MAX_DATA_FRAME = HEADER_SIZE + MAX_PLAINTEXT + TAG_SIZE


class SecurityError(Exception):
    """Fail-closed security error."""


def _valid_node(nid: int) -> bool:
    return 0 < nid < 65535


def valid_unicast_mac(mac: bytes) -> bool:
    return len(mac) == 6 and any(mac) and (mac[0] & 1) == 0


def crc16_ccitt(key: int, body: bytes) -> int:
    crc = 0xFFFF
    for b in bytes([key & 0xFF]) + body:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if (crc & 0x8000) else ((crc << 1) & 0xFFFF)
    return crc


def xor8_transform(key: int, seq: int, data: bytes) -> bytes:
    seq_hi = (seq >> 8) & 0xFF
    seq_lo = seq & 0xFF
    return bytes(b ^ (key ^ seq_hi ^ seq_lo ^ (i & 0xFF)) for i, b in enumerate(data))


@dataclass
class KeyBankEntry:
    node_id: int
    key: int
    mac: bytes
    allowed: bool = True


class KeyBank:
    """Arduino / Gatekeeper KeyBank storing allowed (node_id, key8, mac) tuples."""

    def __init__(self) -> None:
        self.entries: Dict[int, KeyBankEntry] = {}

    def add(self, node_id: int, key: int, mac: bytes, allowed: bool = True) -> None:
        if not _valid_node(node_id) or not (1 <= key <= 255) or not valid_unicast_mac(mac):
            raise SecurityError("Invalid KeyBank entry")
        if node_id in self.entries or any(e.key == key or e.mac == mac for e in self.entries.values()):
            raise SecurityError("Duplicate KeyBank node, key, or MAC")
        self.entries[node_id] = KeyBankEntry(node_id, key, mac, allowed)

    def verify(self, node_id: int, key: int, mac: bytes) -> bool:
        e = self.entries.get(node_id)
        return bool(e and e.allowed and e.key == key and e.mac == mac)

    def set_allowed(self, node_id: int, allowed: bool) -> None:
        if node_id not in self.entries:
            raise SecurityError("Unknown KeyBank node")
        self.entries[node_id].allowed = allowed

    def block(self, node_id: int) -> None:
        self.set_allowed(node_id, False)

    def allow(self, node_id: int) -> None:
        self.set_allowed(node_id, True)


@dataclass
class PeerRecord:
    peer_id: int
    key: int = 0
    mac: bytes = b""
    verified: bool = False


@dataclass
class SessionState:
    active: bool = False
    session_id: int = 0
    tx_seq: int = 0
    rx_max: int = 0
    rx_mask: int = 0

    def replay_ok(self, seq: int) -> bool:
        if seq <= 0:
            return False
        if self.rx_max == 0 or seq > self.rx_max:
            return True
        delta = self.rx_max - seq
        return delta < 64 and ((self.rx_mask >> delta) & 1) == 0

    def replay_commit(self, seq: int) -> None:
        if self.rx_max == 0:
            self.rx_max, self.rx_mask = seq, 1
        elif seq > self.rx_max:
            shift = seq - self.rx_max
            self.rx_mask = 1 if shift >= 64 else (((self.rx_mask << shift) | 1) & 0xFFFFFFFFFFFFFFFF)
            self.rx_max = seq
        else:
            self.rx_mask = (self.rx_mask | (1 << (self.rx_max - seq))) & 0xFFFFFFFFFFFFFFFF


class M05SecurityPython:
    """Gatekeeper / ESP32 Simple8 Per-Device session manager matching C++ SecuritySessionManager."""

    def __init__(
        self,
        local_id: int,
        boot_id: int,
        local_key: int,
        peers: Iterable[PeerRecord],
        local_mac: bytes = b"\x02\x00\x00\x00\x00\x01",
        is_gatekeeper: bool = False,
        max_sequence: int = 0xFFFE,
    ) -> None:
        if not _valid_node(local_id) or boot_id <= 0 or not (1 <= local_key <= 255):
            raise SecurityError("Invalid local identity, boot, or 8-bit key")
        self.local_id = local_id
        self.boot_id = boot_id
        self.local_key = local_key
        self.local_mac = local_mac
        self.is_gatekeeper = is_gatekeeper
        self.max_sequence = max_sequence
        self.peers: Dict[int, PeerRecord] = {}
        self.sessions: Dict[int, SessionState] = {}
        self.join_seq = 0
        for p in peers:
            if not _valid_node(p.peer_id) or p.peer_id == local_id or p.peer_id in self.peers:
                raise SecurityError("Invalid or duplicate peer ID")
            eff_key = p.key if p.key else (0 if is_gatekeeper else local_key)
            if p.verified and not (1 <= eff_key <= 255):
                raise SecurityError("Verified peer requires non-zero 8-bit key")
            self.peers[p.peer_id] = PeerRecord(p.peer_id, eff_key, p.mac, p.verified)
            sid = ((boot_id << 16) | p.peer_id) or 1
            self.sessions[p.peer_id] = SessionState(active=p.verified, session_id=sid)

    def build_join_request(self, gatekeeper_id: int) -> bytes:
        if not _valid_node(gatekeeper_id) or gatekeeper_id == self.local_id or not valid_unicast_mac(self.local_mac):
            raise SecurityError("Invalid join request parameters")
        self.join_seq = (self.join_seq + 1) & 0xFFFF or 1
        body = struct.pack(">BBHHH", PROTO_VER, CTRL_JOIN_REQ, 0, self.local_id, gatekeeper_id)
        body += bytes([self.local_key]) + self.local_mac + struct.pack(">H", self.join_seq)
        return body + struct.pack(">H", crc16_ccitt(self.local_key, body))

    def consume_join_response(self, gatekeeper_id: int, frame: bytes) -> bool:
        if len(frame) != 13:
            raise SecurityError("Invalid JOIN_RESP length")
        ver, mtype, flags, src, dst, decision, _seq = struct.unpack(">BBHHHBH", frame[:11])
        if ver != PROTO_VER or mtype != CTRL_JOIN_RESP or flags != 0 or src != gatekeeper_id or dst != self.local_id:
            raise SecurityError("Invalid JOIN_RESP header")
        expected = struct.pack(">H", crc16_ccitt(self.local_key, frame[:11]))
        if not hmac.compare_digest(expected, frame[11:13]):
            raise SecurityError("Bad JOIN_RESP CRC-16")
        if gatekeeper_id not in self.sessions:
            raise SecurityError("Unknown gatekeeper peer")
        allowed = decision == JOIN_ALLOW
        self.sessions[gatekeeper_id].active = allowed
        return allowed

    def handle_join_request(self, bank: KeyBank, req_frame: bytes) -> Tuple[bool, int, bytes]:
        if len(req_frame) != 19:
            raise SecurityError("Invalid JOIN_REQ length")
        ver, mtype, flags, src, dst = struct.unpack(">BBHHH", req_frame[:8])
        dev_key = req_frame[8]
        mac = req_frame[9:15]
        seq = struct.unpack(">H", req_frame[15:17])[0]
        if ver != PROTO_VER or mtype != CTRL_JOIN_REQ or flags != 0 or not _valid_node(src) or dst != self.local_id or dev_key == 0 or seq == 0:
            raise SecurityError("Malformed JOIN_REQ")
        expected = struct.pack(">H", crc16_ccitt(dev_key, req_frame[:17]))
        if not hmac.compare_digest(expected, req_frame[17:19]):
            raise SecurityError("Bad JOIN_REQ CRC-16")
        allowed = bank.verify(src, dev_key, mac)
        if allowed:
            self.peers[src] = PeerRecord(src, dev_key, mac, verified=True)
            self.sessions[src] = SessionState(active=True, session_id=((self.boot_id << 16) | src) or 1)
        elif src in self.sessions:
            self.sessions[src].active = False
        body = struct.pack(">BBHHHBH", PROTO_VER, CTRL_JOIN_RESP, 0, self.local_id, src, JOIN_ALLOW if allowed else JOIN_BLOCK, seq)
        return allowed, src, body + struct.pack(">H", crc16_ccitt(dev_key, body))

    def block_peer(self, peer_id: int) -> None:
        if peer_id in self.sessions:
            self.sessions[peer_id].active = False

    def seal(self, peer_id: int, msg_type: int, flags: int, plaintext: bytes) -> bytes:
        s, p = self.sessions.get(peer_id), self.peers.get(peer_id)
        if not s or not s.active or not p or not p.key:
            raise SecurityError("Peer blocked or no active session")
        if not (MSG_MIN <= msg_type <= MSG_MAX) or (flags & ~VALID_FLAGS_MASK) or len(plaintext) > MAX_PLAINTEXT:
            raise SecurityError("Invalid data frame parameters")
        if s.tx_seq >= self.max_sequence or s.tx_seq >= 0xFFFF:
            self.sessions.pop(peer_id, None)
            raise SecurityError("Counter exhausted")
        seq = s.tx_seq + 1
        hdr = struct.pack(">BBHHHHH", PROTO_VER, msg_type, flags, self.local_id, peer_id, seq, len(plaintext))
        ct = xor8_transform(p.key, seq, plaintext)
        crc = crc16_ccitt(p.key, hdr + plaintext)
        s.tx_seq = seq
        return hdr + ct + struct.pack(">H", crc)

    def open(self, expected_peer: int, frame: bytes) -> Tuple[int, int, bytes]:
        if len(frame) < HEADER_SIZE + TAG_SIZE or len(frame) > MAX_DATA_FRAME:
            raise SecurityError("Invalid data frame size")
        hdr = frame[:HEADER_SIZE]
        ver, msg_type, flags, src, dst, seq, ct_len = struct.unpack(">BBHHHHH", hdr)
        if ver != PROTO_VER or not (MSG_MIN <= msg_type <= MSG_MAX) or (flags & ~VALID_FLAGS_MASK):
            raise SecurityError("Malformed header")
        if src != expected_peer or dst != self.local_id or seq == 0 or ct_len > MAX_PLAINTEXT or len(frame) != HEADER_SIZE + ct_len + TAG_SIZE:
            raise SecurityError("Header mismatch")
        s, p = self.sessions.get(expected_peer), self.peers.get(expected_peer)
        if not s or not s.active or not p or not p.key or not s.replay_ok(seq):
            raise SecurityError("Peer blocked, session inactive, or replay check failed")
        plaintext = xor8_transform(p.key, seq, frame[HEADER_SIZE:HEADER_SIZE + ct_len])
        expected_crc = struct.pack(">H", crc16_ccitt(p.key, hdr + plaintext))
        if not hmac.compare_digest(expected_crc, frame[HEADER_SIZE + ct_len:]):
            raise SecurityError("CRC-16 verification failed")
        s.replay_commit(seq)
        return msg_type, flags, plaintext

    def invalidate_session(self, peer_id: int) -> None:
        self.sessions.pop(peer_id, None)

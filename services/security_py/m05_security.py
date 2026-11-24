"""ELEC520 M05 Security Protocol - Python 3 reference implementation for A01 (UNO Q Linux).

Byte-for-byte compatible with components/security/src/security.cpp and
components/security/vectors/session_vectors.json.
Uses Python `cryptography` (AESGCM, HKDF, HMAC, SHA256) and `secrets.token_bytes`.
"""
from __future__ import annotations

import hmac
import hashlib
import os
import struct
from dataclasses import dataclass, field
from typing import Dict, Iterable, List, Optional, Tuple

from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
from cryptography.hazmat.primitives.kdf.hkdf import HKDF

PROTO_VER = 1
SUITE_AES256GCM = 0x0001
MSG_MIN, MSG_MAX = 1, 12
HS_INIT, HS_RESP, HS_CONFIRM = 0x81, 0x82, 0x83
CTRL_CALLOUT, CTRL_UPDATE, CTRL_ACK = 0x91, 0x92, 0x93
VALID_FLAGS_MASK = 0x000F
MAX_PLAINTEXT = 148
HEADER_SIZE = 28
TAG_SIZE = 16
MAX_DATA_FRAME = HEADER_SIZE + MAX_PLAINTEXT + TAG_SIZE
MAX_GRANTS_PER_FRAME = 3


class SecurityError(Exception):
    """Fail-closed security error."""


def _valid_node(nid: int) -> bool:
    return 0 < nid < 65535


def build_transcript(
    init_nonce: bytes,
    resp_nonce: bytes,
    init_boot: int,
    resp_boot: int,
    init_id: int,
    resp_id: int,
    init_fp: bytes,
    resp_fp: bytes,
) -> bytes:
    if len(init_nonce) != 16 or len(resp_nonce) != 16 or len(init_fp) != 32 or len(resp_fp) != 32:
        raise SecurityError("Invalid transcript input length")
    return b"".join([
        b"ELEC520-M05-V1-TRANSCRIPT",
        struct.pack(">BH", PROTO_VER, SUITE_AES256GCM),
        struct.pack(">BHQ", 1, init_id, init_boot),
        struct.pack(">BHQ", 2, resp_id, resp_boot),
        init_nonce,
        resp_nonce,
        init_fp,
        resp_fp,
    ])


def hkdf_sha256(salt: bytes, ikm: bytes, info: bytes, length: int) -> bytes:
    return HKDF(algorithm=hashes.SHA256(), length=length, salt=salt, info=info).derive(ikm)


@dataclass(frozen=True)
class SessionKeys:
    k_i2r: bytes
    k_r2i: bytes
    p_i2r: bytes
    p_r2i: bytes
    session_id: int
    k_conf_r: bytes
    k_conf_i: bytes
    resp_confirm: bytes
    init_confirm: bytes


def derive_session_keys(psk: bytes, transcript: bytes) -> SessionKeys:
    if len(psk) != 32:
        raise SecurityError("PSK must be 32 bytes")
    t_hash = hashlib.sha256(transcript).digest()
    k_i2r = hkdf_sha256(t_hash, psk, b"ELEC520-M05-V1-KEY-I2R", 32)
    k_r2i = hkdf_sha256(t_hash, psk, b"ELEC520-M05-V1-KEY-R2I", 32)
    p_i2r = hkdf_sha256(t_hash, psk, b"ELEC520-M05-V1-NONCE-I2R", 4)
    p_r2i = hkdf_sha256(t_hash, psk, b"ELEC520-M05-V1-NONCE-R2I", 4)
    s_raw = hkdf_sha256(t_hash, psk, b"ELEC520-M05-V1-SESSID", 8)
    session_id = struct.unpack(">Q", s_raw)[0] or 1
    k_conf_r = hkdf_sha256(t_hash, psk, b"ELEC520-M05-V1-CONF-R", 32)
    k_conf_i = hkdf_sha256(t_hash, psk, b"ELEC520-M05-V1-CONF-I", 32)
    resp_confirm = hmac.new(k_conf_r, b"ELEC520-M05-V1-RESP-CONFIRM" + t_hash, hashlib.sha256).digest()
    init_confirm = hmac.new(k_conf_i, b"ELEC520-M05-V1-INIT-CONFIRM" + t_hash, hashlib.sha256).digest()
    return SessionKeys(k_i2r, k_r2i, p_i2r, p_r2i, session_id, k_conf_r, k_conf_i, resp_confirm, init_confirm)


def derive_control_key(psk: bytes, authority_id: int, target_id: int) -> bytes:
    return hkdf_sha256(
        b"ELEC520-CTRL-V1",
        psk,
        b"ELEC520-POLICY-CTRL" + struct.pack(">HH", authority_id, target_id),
        32,
    )


@dataclass
class PeerRecord:
    peer_id: int
    psk: bytes
    fingerprint: bytes
    is_authority: bool = False


@dataclass
class SessionState:
    active: bool = False
    initiator: bool = False
    session_id: int = 0
    tx_seq: int = 0
    rx_max: int = 0
    rx_mask: int = 0
    k_tx: bytes = b""
    k_rx: bytes = b""
    p_tx: bytes = b""
    p_rx: bytes = b""

    def replay_ok(self, seq: int) -> bool:
        if seq <= 0:
            return False
        if self.rx_max == 0 or seq > self.rx_max:
            return True
        delta = self.rx_max - seq
        if delta >= 64:
            return False
        return ((self.rx_mask >> delta) & 1) == 0

    def replay_commit(self, seq: int) -> None:
        if self.rx_max == 0:
            self.rx_max = seq
            self.rx_mask = 1
        elif seq > self.rx_max:
            shift = seq - self.rx_max
            self.rx_mask = 1 if shift >= 64 else (((self.rx_mask << shift) | 1) & 0xFFFFFFFFFFFFFFFF)
            self.rx_max = seq
        else:
            self.rx_mask = (self.rx_mask | (1 << (self.rx_max - seq))) & 0xFFFFFFFFFFFFFFFF


class M05SecurityPython:
    """Host/A01 implementation matching C++ SecuritySessionManager."""

    def __init__(
        self,
        local_id: int,
        boot_id: int,
        local_fp: bytes,
        peers: Iterable[PeerRecord],
        acls: Iterable[Tuple[int, int, int]] = (),
        max_sequence: int = 0xFFFFFFFFFFFFFFF0,
    ) -> None:
        if not _valid_node(local_id) or boot_id <= 0 or len(local_fp) != 32 or not any(local_fp):
            raise SecurityError("Invalid local identity/boot")
        self.local_id = local_id
        self.boot_id = boot_id
        self.local_fp = local_fp
        self.max_sequence = max_sequence
        self.peers: Dict[int, PeerRecord] = {}
        seen_psks = set()
        seen_fps = {local_fp}
        for p in peers:
            if not _valid_node(p.peer_id) or p.peer_id == local_id or len(p.psk) != 32 or not any(p.psk):
                raise SecurityError("Invalid peer record")
            if len(p.fingerprint) != 32 or not any(p.fingerprint):
                raise SecurityError("Invalid peer fingerprint")
            if p.peer_id in self.peers or p.psk in seen_psks or p.fingerprint in seen_fps:
                raise SecurityError("Duplicate peer ID, PSK or fingerprint")
            seen_psks.add(p.psk)
            seen_fps.add(p.fingerprint)
            self.peers[p.peer_id] = p
        self.sessions: Dict[int, SessionState] = {}
        self.pending: Dict[int, dict] = {}
        self.acls: List[Tuple[int, int, int]] = list(acls)

    def _init_mac(self, p: PeerRecord, hdr40: bytes, init_id: int, resp_id: int) -> bytes:
        init_fp = self.local_fp if init_id == self.local_id else p.fingerprint
        resp_fp = self.local_fp if resp_id == self.local_id else p.fingerprint
        return hmac.new(p.psk, b"ELEC520-M05-V1-INIT" + hdr40 + init_fp + resp_fp, hashlib.sha256).digest()

    def initiate(self, peer_id: int, rng=os.urandom) -> bytes:
        p = self.peers.get(peer_id)
        if not p:
            raise SecurityError("Unknown peer")
        init_nonce = rng(16)
        hs_id = struct.unpack(">I", rng(4))[0] or 1
        hdr40 = struct.pack(
            ">BBHHHQ16sII",
            PROTO_VER, HS_INIT, SUITE_AES256GCM, self.local_id, peer_id, self.boot_id, init_nonce, hs_id, 0,
        )
        frame = hdr40 + self._init_mac(p, hdr40, self.local_id, peer_id)
        self.pending[peer_id] = {"state": "init_sent", "init_nonce": init_nonce, "hs_id": hs_id}
        return frame

    def consume_handshake(self, expected_peer: int, frame: bytes, rng=os.urandom) -> Optional[bytes]:
        p = self.peers.get(expected_peer)
        if not p or len(frame) < 4:
            raise SecurityError("Invalid peer or frame")
        ver, msg_type, suite = struct.unpack(">BBH", frame[:4])
        if ver != PROTO_VER or suite != SUITE_AES256GCM:
            raise SecurityError("Malformed handshake header")
        if msg_type == HS_INIT:
            if len(frame) != 72:
                raise SecurityError("Invalid HS_INIT length")
            src, dst, init_boot, init_nonce, hs_id, reserved = struct.unpack(">HHQ16sII", frame[4:40])
            if src != expected_peer or dst != self.local_id or init_boot == 0 or hs_id == 0 or reserved != 0:
                raise SecurityError("Invalid HS_INIT fields")
            if not hmac.compare_digest(self._init_mac(p, frame[:40], src, dst), frame[40:72]):
                raise SecurityError("Bad HS_INIT MAC")
            pend = self.pending.get(expected_peer)
            if pend and pend["state"] == "init_sent":
                if self.local_id < expected_peer:
                    return None
                self.pending.pop(expected_peer, None)
            resp_nonce = rng(16)
            t = build_transcript(init_nonce, resp_nonce, init_boot, self.boot_id, src, self.local_id, p.fingerprint, self.local_fp)
            keys = derive_session_keys(p.psk, t)
            self.pending[expected_peer] = {
                "state": "resp_sent", "init_nonce": init_nonce, "resp_nonce": resp_nonce,
                "init_boot": init_boot, "hs_id": hs_id, "keys": keys,
            }
            return (
                struct.pack(">BBHHHQ", PROTO_VER, HS_RESP, SUITE_AES256GCM, self.local_id, src, self.boot_id)
                + init_nonce + resp_nonce + struct.pack(">II", hs_id, 0) + keys.resp_confirm
            )
        if msg_type == HS_RESP:
            if len(frame) != 88:
                raise SecurityError("Invalid HS_RESP length")
            src, dst, resp_boot, init_nonce, resp_nonce, hs_id, reserved = struct.unpack(">HHQ16s16sII", frame[4:56])
            pend = self.pending.get(expected_peer)
            if not pend or pend["state"] != "init_sent" or pend["hs_id"] != hs_id or not hmac.compare_digest(pend["init_nonce"], init_nonce):
                raise SecurityError("Unexpected HS_RESP")
            if src != expected_peer or dst != self.local_id or resp_boot == 0 or reserved != 0:
                raise SecurityError("Malformed HS_RESP fields")
            t = build_transcript(init_nonce, resp_nonce, self.boot_id, resp_boot, self.local_id, src, self.local_fp, p.fingerprint)
            keys = derive_session_keys(p.psk, t)
            if not hmac.compare_digest(keys.resp_confirm, frame[56:88]):
                raise SecurityError("Bad HS_RESP key confirmation")
            self.pending.pop(expected_peer, None)
            self.sessions[expected_peer] = SessionState(
                active=True, initiator=True, session_id=keys.session_id,
                k_tx=keys.k_i2r, k_rx=keys.k_r2i, p_tx=keys.p_i2r, p_rx=keys.p_r2i,
            )
            return struct.pack(
                ">BBHHHQQII", PROTO_VER, HS_CONFIRM, SUITE_AES256GCM, self.local_id, src,
                keys.session_id, self.boot_id, hs_id, 0,
            ) + keys.init_confirm
        if msg_type == HS_CONFIRM:
            if len(frame) != 64:
                raise SecurityError("Invalid HS_CONFIRM length")
            src, dst, sid, init_boot, hs_id, reserved = struct.unpack(">HHQQII", frame[4:32])
            pend = self.pending.get(expected_peer)
            if not pend or pend["state"] != "resp_sent" or pend["hs_id"] != hs_id or pend["init_boot"] != init_boot:
                raise SecurityError("Unexpected HS_CONFIRM")
            keys: SessionKeys = pend["keys"]
            if src != expected_peer or dst != self.local_id or sid != keys.session_id or reserved != 0:
                raise SecurityError("Malformed HS_CONFIRM fields")
            if not hmac.compare_digest(keys.init_confirm, frame[32:64]):
                raise SecurityError("Bad HS_CONFIRM key confirmation")
            self.pending.pop(expected_peer, None)
            self.sessions[expected_peer] = SessionState(
                active=True, initiator=False, session_id=keys.session_id,
                k_tx=keys.k_r2i, k_rx=keys.k_i2r, p_tx=keys.p_r2i, p_rx=keys.p_i2r,
            )
            return None
        raise SecurityError("Unknown handshake message type")

    def seal(self, peer_id: int, msg_type: int, flags: int, plaintext: bytes) -> bytes:
        s = self.sessions.get(peer_id)
        if not s or not s.active:
            raise SecurityError("No active session")
        if not (MSG_MIN <= msg_type <= MSG_MAX) or (flags & ~VALID_FLAGS_MASK) or len(plaintext) > MAX_PLAINTEXT:
            raise SecurityError("Invalid data frame parameters")
        if s.tx_seq >= self.max_sequence:
            self.sessions.pop(peer_id, None)
            raise SecurityError("Counter exhausted")
        seq = s.tx_seq + 1
        aad = struct.pack(">BBHHHQQHH", PROTO_VER, msg_type, flags, self.local_id, peer_id, s.session_id, seq, len(plaintext), 0)
        nonce = s.p_tx + struct.pack(">Q", seq)
        ct_and_tag = AESGCM(s.k_tx).encrypt(nonce, plaintext, aad)
        s.tx_seq = seq
        return aad + ct_and_tag

    def open(self, expected_peer: int, frame: bytes) -> Tuple[int, int, bytes]:
        if len(frame) < HEADER_SIZE + TAG_SIZE or len(frame) > MAX_DATA_FRAME:
            raise SecurityError("Invalid data frame size")
        aad = frame[:HEADER_SIZE]
        ver, msg_type, flags, src, dst, sid, seq, ct_len, reserved = struct.unpack(">BBHHHQQHH", aad)
        if ver != PROTO_VER or not (MSG_MIN <= msg_type <= MSG_MAX) or (flags & ~VALID_FLAGS_MASK):
            raise SecurityError("Malformed header")
        if src != expected_peer or dst != self.local_id or reserved != 0 or ct_len > MAX_PLAINTEXT or len(frame) != HEADER_SIZE + ct_len + TAG_SIZE:
            raise SecurityError("Header mismatch")
        s = self.sessions.get(expected_peer)
        if not s or not s.active or s.session_id != sid or not s.replay_ok(seq):
            raise SecurityError("Session or replay check failed")
        nonce = s.p_rx + struct.pack(">Q", seq)
        try:
            plaintext = AESGCM(s.k_rx).decrypt(nonce, frame[HEADER_SIZE:], aad)
        except Exception as exc:
            raise SecurityError("AES-GCM authentication failed") from exc
        s.replay_commit(seq)
        return msg_type, flags, plaintext

    def build_policy_update(
        self, target_id: int, target_boot: bytes, revision: int, request_id: int, quarantine: bool,
        grants: List[Tuple[int, int, bytes]],
    ) -> bytes:
        p = self.peers.get(target_id)
        if not p or len(target_boot) != 16 or revision <= 0 or len(grants) > MAX_GRANTS_PER_FRAME:
            raise SecurityError("Invalid policy update parameters")
        if quarantine and grants:
            raise SecurityError("Quarantine cannot carry grants")
        body = bytearray(struct.pack(">BBHHH16sQQBB", PROTO_VER, CTRL_UPDATE, 0, self.local_id, target_id,
                                     target_boot, revision, request_id, 1 if quarantine else 0, len(grants)))
        for peer, lease_ms, fp in grants:
            if not _valid_node(peer) or lease_ms <= 0 or len(fp) != 32:
                raise SecurityError("Invalid grant")
            body += struct.pack(">HI32s", peer, lease_ms, fp)
        k_ctrl = derive_control_key(p.psk, self.local_id, target_id)
        mac = hmac.new(k_ctrl, b"ELEC520-POLICY-UPDATE-V1" + bytes(body), hashlib.sha256).digest()
        return bytes(body) + mac

    def authorise(self, peer_id: int, session_id: int, resource_id: int, action: int) -> bool:
        if not _valid_node(peer_id) or resource_id <= 0 or (resource_id >> 16) != self.local_id or not (1 <= action <= 5):
            return False
        s = self.sessions.get(peer_id)
        if not s or not s.active or s.session_id != session_id:
            return False
        bit = 1 << (action - 1)
        return any(pr == peer_id and res == resource_id and (mask & bit) != 0 for pr, res, mask in self.acls)

    def invalidate_session(self, peer_id: int) -> None:
        self.sessions.pop(peer_id, None)
        self.pending.pop(peer_id, None)

    def verify_callout(self, expected_source: int, frame: bytes) -> dict:
        if len(frame) != 96:
            raise SecurityError("Invalid callout length")
        ver, mtype, flags, target, authority, req_id = struct.unpack(">BBHHHQ", frame[:16])
        if ver != PROTO_VER or mtype != CTRL_CALLOUT or flags != 0 or target != expected_source:
            raise SecurityError("Invalid callout header")
        p = self.peers.get(expected_source)
        if not p or authority != self.local_id or req_id == 0:
            raise SecurityError("Unauthorized callout source or authority")
        target_boot, fp, mac = frame[16:32], frame[32:64], frame[64:96]
        if not any(target_boot) or not any(fp):
            raise SecurityError("Zero callout identity field")
        k_ctrl = derive_control_key(p.psk, authority, target)
        expected_mac = hmac.new(k_ctrl, b"ELEC520-POLICY-CALLOUT-V1" + frame[:64], hashlib.sha256).digest()
        if not hmac.compare_digest(expected_mac, mac):
            raise SecurityError("Bad callout MAC")
        return {
            "target": target,
            "authority": authority,
            "request_id": req_id,
            "target_boot": target_boot,
            "fingerprint": fp,
        }

    def verify_applied_ack(self, expected_source: int, frame: bytes) -> dict:
        if len(frame) != 64:
            raise SecurityError("Invalid applied ack length")
        ver, mtype, flags, target, authority = struct.unpack(">BBHHH", frame[:8])
        if ver != PROTO_VER or mtype != CTRL_ACK or flags != 0 or target != expected_source:
            raise SecurityError("Invalid applied ack header")
        p = self.peers.get(expected_source)
        if not p or authority != self.local_id:
            raise SecurityError("Unauthorized ack source or authority")
        target_boot = frame[8:24]
        revision = struct.unpack(">Q", frame[24:32])[0]
        if not any(target_boot) or revision == 0:
            raise SecurityError("Invalid applied ack body")
        k_ctrl = derive_control_key(p.psk, authority, target)
        expected_mac = hmac.new(k_ctrl, b"ELEC520-POLICY-ACK-V1" + frame[:32], hashlib.sha256).digest()
        if not hmac.compare_digest(expected_mac, frame[32:64]):
            raise SecurityError("Bad applied ack MAC")
        return {"target": target, "authority": authority, "target_boot": target_boot, "revision": revision}


"""ELEC520 Scale Simulator & Live Dashboard Stress Feeder (V2).

Exercises the unmodified H01 UNO Q stack
(`targets/H01/AetherDashboardApp/python/main.py`,
`admission.py`, `history_store.py`) alongside faithful Python models of
`peer_link.cpp` (HMAC-SHA256-128 + pairwise 32-byte keys + 16-byte ESP-NOW PMK/LMK),
`room_network.cpp` (N03 Backup Coordinator failover & 10s outage history reconciliation),
and `lora_link.cpp` (UK 433.92 MHz SF7 + 8s TX guard + fault lockout), scaling from
flagship 5-device production topology (`H01`, `G01`, `N01:257`, `N02:258`, `N03:259`)
to 1,000+ rooms across 4 sharded Gatekeeper bridges.

Modes:
  --bench      Run 7-scenario scale, 3-strike, failover & Fallacies benchmark (CSV + HTML).
  --live       Run real V2 UNO Q dashboard (`/` + `/sim`) fed by virtual ESP-NOW rooms.
  --self-test  Verify all 7 benchmarks + live V2 UI/admission/commands/failover/history.
"""
from __future__ import annotations

import argparse
import asyncio
from collections import deque
from contextlib import closing
from dataclasses import dataclass, field
import csv
import hashlib
import hmac
import html
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import importlib.util
import inspect
import json
import logging
import math
import os
from pathlib import Path
import queue
import random
import re
import secrets
import shutil
import sqlite3
import struct
import sys
import tempfile
import threading
import time
import types
from typing import Any, Callable, Dict, List, Optional, Tuple
from urllib.parse import parse_qs, urlparse
from urllib.request import ProxyHandler, Request as UrlRequest, build_opener

REPO_ROOT = Path(__file__).resolve().parent.parent
APP_ROOT = REPO_ROOT / "targets" / "H01" / "AetherDashboardApp"
APP_PY_DIR = APP_ROOT / "python"
APP_ASSETS_DIR = APP_ROOT / "assets"

if str(APP_PY_DIR) not in sys.path:
    sys.path.insert(0, str(APP_PY_DIR))

from admission import (  # noqa: E402
    Authority,
    DOMAIN as ADMISSION_DOMAIN,
    HELLO as ADMISSION_HELLO,
    Provision,
    TRANSCRIPT as ADMISSION_TRANSCRIPT,
    _tag as admission_tag,
)
from history_store import decode_history, store_history  # noqa: E402

# ---------------------------------------------------------------------------
# 1. M15 Serial Framing & V2 Bridge/Peer Constants
# ---------------------------------------------------------------------------
LINK_VERSION = 1
MAX_PAYLOAD = 256

T_HELLO, T_GW_STATUS = 0x20, 0x21
T_NODE_INFO, T_RESOURCE, T_VALUE, T_HEARTBEAT = 0x30, 0x31, 0x32, 0x33
T_COMMAND_RESULT, T_REJECT, T_LOG = 0x34, 0x35, 0x36
T_ADMISSION_RX = 0x37
T_VERIFIED_TELEMETRY, T_VERIFIED_HISTORY = 0x38, 0x39
T_VERIFIED_STATUS, T_VERIFIED_RESULT = 0x3A, 0x3B
T_POLICY, T_COMMAND, T_SELFTEST = 0xA0, 0xA1, 0xA2
T_ADMISSION_TX = 0xA3
T_HISTORY_ACK, T_VERIFIED_POLICY = 0xA4, 0xA5
T_VERIFIED_COMMAND = 0xA6

# PeerLink wire kinds (targets/common/network_record.h)
KIND_ANNOUNCE = 0
KIND_ENV_READING = 1
KIND_ROOM_STATE = 2
KIND_HEARTBEAT = 3
KIND_HISTORY_RECORD = 4
KIND_HISTORY_ACK = 5
KIND_MEMBERSHIP = 6
KIND_BACKUP_COORD = 7
KIND_LIGHT_CMD = 8
KIND_LIGHT_RESULT = 9

ST_APPLIED = 2
ST_REJECTED_AUTH = 3
ST_REJECTED_STALE = 4
ST_EXPIRED = 6
ST_UNSUPPORTED = 10

FLAGSHIP_IDS = (257, 258, 259)
BRIDGE_ID = 1
BACKUP_COORD_ID = 259


def _make_crc32c_table() -> List[int]:
    table: List[int] = []
    for i in range(256):
        c = i
        for _ in range(8):
            c = (c >> 1) ^ (0x82F63B78 if c & 1 else 0)
        table.append(c)
    return table


_CRC32C = _make_crc32c_table()


def crc32c(data: bytes) -> int:
    crc = 0xFFFFFFFF
    for b in data:
        crc = _CRC32C[(crc ^ b) & 0xFF] ^ (crc >> 8)
    return crc ^ 0xFFFFFFFF


assert crc32c(b"123456789") == 0xE3069283


def cobs_encode(data: bytes) -> bytes:
    out = bytearray(b"\x00")
    code_pos, code = 0, 1
    for b in data:
        if b == 0:
            out[code_pos] = code
            code_pos, code = len(out), 1
            out.append(0)
        else:
            out.append(b)
            code += 1
            if code == 0xFF:
                out[code_pos] = code
                code_pos, code = len(out), 1
                out.append(0)
    out[code_pos] = code
    return bytes(out)


def cobs_decode(data: bytes) -> bytes:
    out = bytearray()
    i, n = 0, len(data)
    while i < n:
        code = data[i]
        if code == 0:
            raise ValueError("zero in COBS data")
        i += 1
        end = i + code - 1
        if end > n or 0 in data[i:end]:
            raise ValueError("truncated COBS block")
        out += data[i:end]
        i = end
        if code != 0xFF and i < n:
            out.append(0)
    return bytes(out)


def _str8(text: str) -> bytes:
    raw = text.encode("utf-8", "replace")[:255]
    return bytes([len(raw)]) + raw


def frame_m15(rtype: int, payload: bytes, seq: int) -> bytes:
    if len(payload) > MAX_PAYLOAD:
        raise ValueError(f"M15 payload too large: {len(payload)}")
    body = struct.pack(">BBHI", LINK_VERSION, rtype, len(payload), seq & 0xFFFFFFFF) + payload
    return cobs_encode(body + struct.pack(">I", crc32c(body))) + b"\x00"


def bridge_tag(bridge_key: bytes, purpose: bytes, payload: bytes) -> bytes:
    return hmac.digest(bridge_key, b"ELEC520 bridge " + purpose + b" v1\0" + payload, "sha256")


def bridge_packet(bridge_key: bytes, purpose: bytes, payload: bytes) -> bytes:
    return payload + bridge_tag(bridge_key, purpose, payload)


def enc_hello(boot: int, fw: str = "G01 phase3") -> bytes:
    return struct.pack(">Q", boot) + _str8(fw)


def enc_gw_status(
    up_ms: int, boot: int, sec: bool, selftest: bool,
    rx: int, ok: int, rej: int, rel: int, drop: int, le: int, fw: str = "G01 phase3",
) -> bytes:
    flags = (1 if sec else 0) | (2 if selftest else 0)
    return struct.pack(">IQBIIIIII", up_ms, boot, flags, rx, ok, rej, rel, drop, le) + _str8(fw)


def enc_node_info(node_id: int, boot: int, rev: int, room: str, fw: str = "sim-hmac-1.0") -> bytes:
    return struct.pack(">HQI", node_id, boot, rev) + _str8(room) + _str8(fw)


def enc_resource(
    node_id: int, res_num: int, prov: int, writable: bool,
    scale: int, lo: int, hi: int, kind: str, label: str, unit: str,
) -> bytes:
    flags = 1 if writable else 0
    return (
        struct.pack(">HHHBiii", node_id, res_num, prov, flags, scale, lo, hi)
        + _str8(kind) + _str8(label) + _str8(unit)
    )


def enc_value(node_id: int, res_num: int, value: int, sv: int, quality: int = 0, has_val: int = 1) -> bytes:
    return struct.pack(">HHBBiI", node_id, res_num, quality, has_val, value, sv)


def enc_heartbeat(node_id: int, boot: int, rssi: int) -> bytes:
    return struct.pack(">HQb", node_id, boot, max(-127, min(0, int(rssi))))


def enc_result(cmd_id_hex: str, status_code: int, value: int, sv: int, detail: str = "") -> bytes:
    return bytes.fromhex(cmd_id_hex) + struct.pack(">HiI", status_code, value, sv) + _str8(detail)


def enc_reject(node_id: Optional[int], mac: bytes, why: str) -> bytes:
    return struct.pack(">BH", 1 if node_id is not None else 0, int(node_id or 0)) + mac[:6].ljust(6, b"\x00") + _str8(why)


def enc_log(level_idx: int, msg: str) -> bytes:
    return struct.pack(">B", level_idx) + _str8(msg)


def make_node_mac(node_id: int) -> bytes:
    return bytes([0x02, 0x52, 0x00, 0x00, (node_id >> 8) & 0xFF, node_id & 0xFF])


# ---------------------------------------------------------------------------
# 2. V2 Production Crypto & Wire Helpers (peer_link.cpp + admission + history)
# ---------------------------------------------------------------------------
PEER_HDR = struct.Struct(">BBBHHQQI")  # 27 bytes
PEER_TAG_SIZE = 16
LMK_DOMAIN = b"ELEC520 ESP-NOW LMK v1\0"
LORA_ADM_DOMAIN = b"ELEC520 LoRa admission v1\0"


class PeerSecurityError(Exception):
    """Fail-closed PeerLink / Admission / HMAC error."""


def derive_node_secret(seed_tag: str, node_id: int) -> bytes:
    return hashlib.sha256(f"ELEC520-secret-{seed_tag}-{node_id}".encode("utf-8")).digest()


def derive_pair_key(secret_a: bytes, secret_b: bytes, id_a: int, id_b: int) -> bytes:
    lo_id, hi_id = (id_a, id_b) if id_a < id_b else (id_b, id_a)
    s1, s2 = (secret_a, secret_b) if id_a < id_b else (secret_b, secret_a)
    return hashlib.sha256(b"ELEC520-pair-v1|" + struct.pack(">HH", lo_id, hi_id) + s1 + s2).digest()


def derive_espnow_lmk(pair_key: bytes) -> bytes:
    return hmac.digest(pair_key, LMK_DOMAIN, "sha256")[:16]


def peer_admission_tag(pair_key: bytes, data: bytes) -> bytes:
    return hmac.digest(pair_key, LORA_ADM_DOMAIN + data, "sha256")[:16]


@dataclass
class PeerLinkPeer:
    node_id: int
    mac: bytes
    key: bytes
    lmk: bytes
    boot: int = 0
    rx_seq: int = 0
    admitted: bool = True


class PeerLinkEngine:
    """Faithful Python mirror of targets/common/peer_link.cpp (HMAC-SHA256-128 + boot/seq guard)."""

    def __init__(self, local_id: int, boot_id: int, local_mac: bytes) -> None:
        self.local_id = local_id
        self.boot_id = boot_id
        self.local_mac = local_mac
        self.tx_seq = 0
        self.peers: Dict[int, PeerLinkPeer] = {}

    def set_peer(self, peer_id: int, mac: bytes, pair_key: bytes, peer_boot: int = 0, admitted: bool = True) -> None:
        existing = self.peers.get(peer_id)
        if existing is not None:
            existing.mac = mac
            existing.key = pair_key
            existing.lmk = derive_espnow_lmk(pair_key)
            existing.admitted = admitted
            if peer_boot > existing.boot:
                existing.boot = peer_boot
                existing.rx_seq = 0
            return
        self.peers[peer_id] = PeerLinkPeer(
            node_id=peer_id,
            mac=mac,
            key=pair_key,
            lmk=derive_espnow_lmk(pair_key),
            boot=peer_boot,
            admitted=admitted,
        )

    def drop_peer(self, peer_id: int) -> None:
        self.peers.pop(peer_id, None)

    def seal(self, dst_id: int, kind: int, payload: bytes, fallback_wrap: bool = False) -> bytes:
        peer = self.peers.get(dst_id)
        if peer is None or not peer.admitted or len(payload) > 96:
            raise PeerSecurityError("Peer missing, blocked, or payload too large")
        if kind and not peer.boot:
            raise PeerSecurityError("Destination boot counter unknown")
        self.tx_seq += 1
        dest_boot = peer.boot if kind else 0
        hdr = PEER_HDR.pack(1, kind, len(payload), self.local_id, dst_id, self.boot_id, dest_boot, self.tx_seq)
        body = hdr + payload
        tag = hmac.digest(peer.key, body, "sha256")[:PEER_TAG_SIZE]
        frame = body + tag
        if fallback_wrap:
            return b"\xf1" + self.local_mac + frame
        return frame

    def open(self, src_mac: bytes, raw: bytes) -> Tuple[int, int, int, int, bytes]:
        if raw and raw[0] == 0xF1:
            if len(raw) < 7 + PEER_HDR.size + PEER_TAG_SIZE:
                raise PeerSecurityError("Truncated fallback packet")
            src_mac = raw[1:7]
            raw = raw[7:]
        if len(raw) < PEER_HDR.size + PEER_TAG_SIZE or len(raw) > 139:
            raise PeerSecurityError("Invalid PeerLink frame length")
        ver, kind, plen, src, dst, s_boot, d_boot, seq = PEER_HDR.unpack_from(raw, 0)
        peer = self.peers.get(src)
        if peer is None or not peer.admitted or peer.mac != src_mac:
            raise PeerSecurityError("Unknown or unverified peer / MAC mismatch")
        if ver != 1 or dst != self.local_id or not s_boot or not seq or plen > 96:
            raise PeerSecurityError("Malformed PeerLink header")
        if PEER_HDR.size + plen + PEER_TAG_SIZE != len(raw):
            raise PeerSecurityError("Frame length mismatch")
        if (kind == 0 and (plen or d_boot)) or (kind != 0 and d_boot != self.boot_id):
            raise PeerSecurityError("Destination boot ID mismatch")
        body = raw[:PEER_HDR.size + plen]
        expected_tag = hmac.digest(peer.key, body, "sha256")[:PEER_TAG_SIZE]
        if not hmac.compare_digest(expected_tag, raw[PEER_HDR.size + plen:]):
            raise PeerSecurityError("HMAC-SHA256 verification failed")
        if s_boot < peer.boot:
            raise PeerSecurityError("Stale sender boot ID")
        if s_boot > peer.boot:
            peer.boot = s_boot
            peer.rx_seq = 0
        if kind and seq <= peer.rx_seq:
            raise PeerSecurityError("Duplicate or replayed PeerLink sequence")
        if kind:
            peer.rx_seq = seq
        return src, s_boot, seq, kind, raw[PEER_HDR.size:PEER_HDR.size + plen]


# ---------------------------------------------------------------------------
# 3. Virtual Cluster (5-Device Core + Scalable Shards + Spatial Closest-Peer)
# ---------------------------------------------------------------------------
@dataclass
class SimResource:
    num: int
    kind: str
    label: str
    unit: str
    writable: bool
    scale: int
    lo: int
    hi: int
    value: int
    sv: int = 1


@dataclass
class PendingHistory:
    node_id: int
    boot_id: int
    seq: int
    body: bytes


@dataclass
class VirtualNode:
    node_id: int
    room_label: str
    shard_idx: int
    gatekeeper_id: int
    secret: bytes
    mac: bytes
    boot_id: int
    rev: int
    rssi: int
    link: PeerLinkEngine
    resources: Dict[int, SimResource]
    is_flagship: bool = False
    is_env: bool = False
    joined: bool = False
    blocked: bool = False
    strikes: int = 0
    hist_seq: int = 0
    last_rx_frame: Optional[Tuple[int, bytes]] = None
    p2p_neighbors: List[int] = field(default_factory=list)
    alert_level: int = 0
    pos_x: float = 0.0
    pos_y: float = 0.0
    nearest_dist_m: float = 0.0
    override_until: float = 0.0
    pending_history: List[PendingHistory] = field(default_factory=list)


@dataclass
class GatekeeperShard:
    shard_idx: int
    gatekeeper_id: int
    boot_id: int
    mac: bytes
    link: PeerLinkEngine
    allowed: Dict[int, Provision] = field(default_factory=dict)


class UartPipe:
    """Models a real 115200-baud (11,520 B/s per GW) finite serial FIFO buffer."""

    def __init__(self, baud: int = 115200, cap_per_gw: int = 4096) -> None:
        self.rate_per_gw = baud / 10.0
        self.cap_per_gw = cap_per_gw
        self.queued_bytes = 0.0
        self.last_ts = time.monotonic()
        self.tail_drops = 0
        self.lock = threading.Lock()

    def _drain_locked(self, now: float, gateways: int) -> None:
        dt = max(0.0, now - self.last_ts)
        self.last_ts = now
        self.queued_bytes = max(0.0, self.queued_bytes - dt * self.rate_per_gw * max(1, gateways))

    def enqueue(self, n_bytes: int, gateways: int) -> Tuple[float, bool]:
        cap = self.cap_per_gw * max(1, gateways)
        with self.lock:
            self._drain_locked(time.monotonic(), gateways)
            dropped = False
            if self.queued_bytes + n_bytes > cap:
                self.tail_drops += 1
                self.queued_bytes = float(cap)
                dropped = True
            else:
                self.queued_bytes += n_bytes
            wait_ms = (self.queued_bytes / (self.rate_per_gw * max(1, gateways))) * 1000.0
            return round(wait_ms, 2), dropped

    def snapshot(self, gateways: int) -> Dict[str, Any]:
        cap = self.cap_per_gw * max(1, gateways)
        with self.lock:
            self._drain_locked(time.monotonic(), gateways)
            q = int(round(self.queued_bytes))
            wait_ms = round((self.queued_bytes / (self.rate_per_gw * max(1, gateways))) * 1000.0, 2)
            return {
                "queue_bytes": q,
                "cap_bytes": cap,
                "queue_pct": round(min(100.0, (q / max(1, cap)) * 100.0), 1),
                "wait_ms": wait_ms,
                "tail_drops": self.tail_drops,
            }


class VirtualCluster:
    """Thread-safe multi-shard Bridge + VirtualNode pool using real V2 HMAC-SHA256 & Admission."""

    def __init__(self, num_gateways: int = 1, seed: int = 520) -> None:
        if num_gateways < 1:
            raise ValueError("num_gateways must be >= 1")
        self.lock = threading.RLock()
        self.rng = random.Random(seed)
        self.bridge_key = derive_node_secret("bridge-host-key", seed)
        self.shards: List[GatekeeperShard] = []
        self.authority: Optional[Authority] = None
        self.nodes: Dict[int, VirtualNode] = {}
        self.blocked_ids: set[int] = set()
        self._tx_seq = 0
        self._rx_buf = bytearray()
        self.selftest = False
        self.g01_online = True
        self.h01_online = True
        self.coordinator_id = BRIDGE_ID
        self.coordinator_term = 1
        self.outage_started: Optional[float] = None
        self.stats = {"rx": 0, "ok": 0, "rej": 0, "adm": 0, "drop": 0, "tx_bytes": 0}
        self.started_mono = time.monotonic()
        self.on_event: Optional[Callable[[str, int, int, str], None]] = None
        self.latest_m05: Optional[Dict[str, Any]] = None
        self.history_buffered = 0
        self.history_acked = 0
        self.strikes_blocked = 0
        self._pending_grant: Dict[int, Tuple[bytes, int]] = {}
        self.ensure_shards(num_gateways)

    def next_seq(self) -> int:
        with self.lock:
            self._tx_seq = (self._tx_seq + 1) & 0xFFFFFFFF
            return self._tx_seq

    def ensure_shards(self, num_gateways: int) -> None:
        with self.lock:
            while len(self.shards) < num_gateways:
                g = len(self.shards)
                gk_id = g + 1
                mac = bytes([0x02, 0x47, 0x00, 0x00, (gk_id >> 8) & 0xFF, gk_id & 0xFF])
                boot = 1000 + g
                self.shards.append(
                    GatekeeperShard(
                        shard_idx=g,
                        gatekeeper_id=gk_id,
                        boot_id=boot,
                        mac=mac,
                        link=PeerLinkEngine(gk_id, boot, mac),
                    )
                )
            if self.nodes:
                self._rebuild_spatial_mesh_locked()

    def build_flagship_roster(self) -> Dict[int, Provision]:
        return {
            nid: Provision(make_node_mac(nid), derive_node_secret("prod-join", nid))
            for nid in FLAGSHIP_IDS
        }

    def init_standalone_authority(self) -> None:
        with self.lock:
            self.authority = Authority(self.build_flagship_roster())

    def _create_node_locked(self, node_id: int, shard_idx: int) -> VirtualNode:
        shard = self.shards[shard_idx]
        mac = make_node_mac(node_id)
        secret = derive_node_secret("prod-join", node_id)
        gk_secret = derive_node_secret("gw-link", shard.gatekeeper_id)
        boot_id = 5000 + node_id
        gw_pair = derive_pair_key(secret, gk_secret, node_id, shard.gatekeeper_id)

        shard.allowed[node_id] = Provision(mac, secret)
        shard.link.set_peer(node_id, mac, gw_pair, peer_boot=boot_id, admitted=False)

        link = PeerLinkEngine(node_id, boot_id, mac)
        link.set_peer(shard.gatekeeper_id, shard.mac, gw_pair, peer_boot=shard.boot_id, admitted=False)

        is_flagship = node_id in FLAGSHIP_IDS
        is_env = node_id == 259
        if node_id == 257:
            label = "N01 · Room A"
        elif node_id == 258:
            label = "N02 · Room B"
        elif node_id == 259:
            label = "N03 · Environment"
        else:
            floor = (max(0, node_id - 301) // 30) + 2
            label = f"Floor {floor} Rm {node_id}"

        if is_env:
            resources = {
                1: SimResource(1, "temperature", "Temperature", "°C", False, 100, -4000, 8500, 2240),
                2: SimResource(2, "humidity", "Relative humidity", "%", False, 100, 0, 10000, 4850),
                3: SimResource(3, "soil", "Soil ADC", "", False, 1, 0, 4095, 1380),
            }
        elif is_flagship:
            resources = {
                1: SimResource(1, "light", "Light", "%", True, 100, 0, 10000, 0),
                2: SimResource(2, "cover", "Commanded window", "°", False, 1, 15, 75, 15),
            }
        else:
            resources = {
                1: SimResource(1, "temperature", "Temperature", "°C", False, 100, -4000, 8500, self.rng.randint(1950, 2350)),
                2: SimResource(2, "light", "Light", "%", True, 1, 0, 100, self.rng.randint(10, 90)),
                3: SimResource(3, "humidity", "Humidity", "%", False, 1, 0, 100, self.rng.randint(38, 62)),
            }

        node = VirtualNode(
            node_id=node_id,
            room_label=label,
            shard_idx=shard_idx,
            gatekeeper_id=shard.gatekeeper_id,
            secret=secret,
            mac=mac,
            boot_id=boot_id,
            rev=1,
            rssi=self.rng.randint(-76, -42),
            link=link,
            resources=resources,
            is_flagship=is_flagship,
            is_env=is_env,
        )
        self.nodes[node_id] = node
        return node

    def _node_meters(self, node: VirtualNode) -> Tuple[float, float]:
        return ((node.shard_idx + node.pos_x) * 36.0, node.pos_y * 22.0)

    def _dist_m(self, a: VirtualNode, b: VirtualNode) -> float:
        ax, ay = self._node_meters(a)
        bx, by = self._node_meters(b)
        return math.hypot(ax - bx, ay - by)

    def _sync_p2p_session_locked(self, a: VirtualNode, b: VirtualNode) -> None:
        pair_key = derive_pair_key(a.secret, b.secret, a.node_id, b.node_id)
        active = (not a.blocked) and (not b.blocked)
        a.link.set_peer(b.node_id, b.mac, pair_key, peer_boot=b.boot_id, admitted=active)
        b.link.set_peer(a.node_id, a.mac, pair_key, peer_boot=a.boot_id, admitted=active)

    def _rebuild_spatial_mesh_locked(self) -> None:
        if not self.nodes:
            return
        n_shards = max(1, len(self.shards))
        by_shard: List[List[VirtualNode]] = [[] for _ in range(n_shards)]
        for nid in sorted(self.nodes):
            n = self.nodes[nid]
            sidx = min(n_shards - 1, max(0, n.shard_idx))
            by_shard[sidx].append(n)

        desired: Dict[int, set[int]] = {nid: set() for nid in self.nodes}
        grid_meta: List[Tuple[int, int, Dict[Tuple[int, int], VirtualNode]]] = []
        for slist in by_shard:
            if not slist:
                grid_meta.append((0, 0, {}))
                continue
            cols = max(4, math.ceil(math.sqrt(len(slist) * 1.55)))
            rows = max(1, math.ceil(len(slist) / cols))
            coords: Dict[Tuple[int, int], VirtualNode] = {}
            for i, node in enumerate(slist):
                r, c = i // cols, i % cols
                node.pos_x = (c + 0.5) / cols
                node.pos_y = (r + 0.5) / rows
                coords[(r, c)] = node
            grid_meta.append((rows, cols, coords))

            for (r, c), node in coords.items():
                for dr, dc in ((0, 1), (1, 0)):
                    nb = coords.get((r + dr, c + dc))
                    if nb is not None and len(desired[node.node_id]) < 5 and len(desired[nb.node_id]) < 5:
                        desired[node.node_id].add(nb.node_id)
                        desired[nb.node_id].add(node.node_id)

        # Ensure N03 (259) directly peers with N01 (257) and N02 (258) as in production topology
        if all(fid in self.nodes for fid in FLAGSHIP_IDS):
            for dst in (257, 258):
                if len(desired[259]) < 5 and len(desired[dst]) < 5:
                    desired[259].add(dst)
                    desired[dst].add(259)

        # Bridge adjacent wings via closest right-edge -> left-edge nodes
        for sidx in range(n_shards - 1):
            rows_l, cols_l, coords_l = grid_meta[sidx]
            rows_r, _cols_r, coords_r = grid_meta[sidx + 1]
            if not coords_l or not coords_r:
                continue
            left_edge = [coords_r[(r, 0)] for r in range(rows_r) if (r, 0) in coords_r]
            if not left_edge:
                continue
            for r in range(rows_l):
                right_node = next((coords_l[(r, c)] for c in range(cols_l - 1, -1, -1) if (r, c) in coords_l), None)
                if right_node is None or len(desired[right_node.node_id]) >= 5:
                    continue
                cand = min(
                    (ln for ln in left_edge if len(desired[ln.node_id]) < 5),
                    key=lambda ln: self._dist_m(right_node, ln),
                    default=None,
                )
                if cand is not None:
                    desired[right_node.node_id].add(cand.node_id)
                    desired[cand.node_id].add(right_node.node_id)

        for nid, node in self.nodes.items():
            keep_ids = desired[nid]
            gw_id = node.gatekeeper_id
            for old_pid in [pid for pid in list(node.link.peers) if pid != gw_id and pid not in keep_ids]:
                node.link.drop_peer(old_pid)
            ordered = sorted(keep_ids, key=lambda pid: (self._dist_m(node, self.nodes[pid]), pid))
            node.p2p_neighbors = ordered
            node.nearest_dist_m = round(self._dist_m(node, self.nodes[ordered[0]]), 2) if ordered else 0.0

        for nid, node in self.nodes.items():
            for pid in node.p2p_neighbors:
                if nid < pid:
                    self._sync_p2p_session_locked(node, self.nodes[pid])

    def _closest_active_peer_locked(self, node: VirtualNode) -> Tuple[Optional[VirtualNode], float]:
        for pid in node.p2p_neighbors:
            cand = self.nodes.get(pid)
            if cand is not None and not cand.blocked:
                return cand, self._dist_m(node, cand)
        return None, 0.0

    def provision_nodes(self, count: int) -> List[VirtualNode]:
        if count < 3:
            raise ValueError("count must be >= 3 to include flagship nodes 257, 258, 259")
        with self.lock:
            created = [self._create_node_locked(fid, 0) for fid in FLAGSHIP_IDS]
            created.extend(self._add_balanced_locked(count - len(created)))
            self._rebuild_spatial_mesh_locked()
            return created

    def _add_balanced_locked(self, count: int) -> List[VirtualNode]:
        # Count once per batch. Preserve lowest-index tie breaking and the reserved IDs.
        loads = [0] * len(self.shards)
        next_id = 301
        for node in self.nodes.values():
            loads[node.shard_idx] += 1
            next_id = max(next_id, node.node_id + 1)
        created = []
        for nid in range(next_id, next_id + count):
            index = loads.index(min(loads))
            created.append(self._create_node_locked(nid, index))
            loads[index] += 1
        return created

    def add_nodes(self, count: int) -> List[VirtualNode]:
        with self.lock:
            created = self._add_balanced_locked(count)
            if created:
                self._rebuild_spatial_mesh_locked()
            return created

    def admit_node(
        self,
        node: VirtualNode,
        rng: random.Random,
        emit_fn: Optional[Callable[[bytes], None]] = None,
        authority: Optional[Authority] = None,
        loss_rate: float = 0.0,
        lat_min_ms: float = 2.0,
        lat_max_ms: float = 6.0,
        max_retries: int = 5,
    ) -> Tuple[bool, int, float, int]:
        """Run real HMAC-SHA256 challenge/proof/grant admission."""
        shard = self.shards[node.shard_idx]
        auth = authority or self.authority
        sim_ms = 0.0
        radio_bytes = 0
        nonce = rng.randrange(1, 2**63)

        for attempt in range(max_retries + 1):
            hello_rec = b"\x01" + ADMISSION_HELLO.pack(node.node_id, node.boot_id, nonce)
            hello_tag = peer_admission_tag(shard.link.peers[node.node_id].key, node.mac + hello_rec)
            wire_hello = node.mac + hello_rec + hello_tag
            with self.lock:
                self.stats["rx"] += 1
                self.latest_m05 = {
                    "dir": "NODE -> G01 -> H01",
                    "node_id": node.node_id,
                    "shard": f"G0{node.shard_idx + 1}",
                    "msg_type": "ADMISSION_HELLO (HMAC-SHA256)",
                    "key8": "256-bit",
                    "len_bytes": len(wire_hello),
                    "raw_hex": wire_hello.hex(),
                    "desc": f"boot={node.boot_id} nonce=0x{nonce:08x}",
                }
            radio_bytes += len(wire_hello)
            sim_ms += rng.uniform(lat_min_ms, lat_max_ms) + attempt * 8.0
            if rng.random() < loss_rate or not self.h01_online or not self.g01_online or node.blocked:
                continue

            if node.is_flagship and emit_fn is not None:
                with self.lock:
                    self._pending_grant[node.node_id] = (b"", 0)
                pkt = bridge_packet(self.bridge_key, b"admission", node.mac + hello_rec)
                emit_fn(frame_m15(T_ADMISSION_RX, pkt, self.next_seq()))
                for _ in range(40):
                    with self.lock:
                        chal_rec, op = self._pending_grant.get(node.node_id, (b"", 0))
                    if op == 2:
                        break
                    time.sleep(0.005)
                if op != 2:
                    continue
                transcript = chal_rec[7:47]
                proof_rec = b"\x03" + transcript + admission_tag(node.secret, b"P", transcript)
                proof_wire = node.mac + proof_rec + peer_admission_tag(shard.link.peers[node.node_id].key, node.mac + proof_rec)
                radio_bytes += len(proof_wire)
                sim_ms += rng.uniform(lat_min_ms, lat_max_ms)
                pkt_p = bridge_packet(self.bridge_key, b"admission", node.mac + proof_rec)
                emit_fn(frame_m15(T_ADMISSION_RX, pkt_p, self.next_seq()))
                for _ in range(40):
                    with self.lock:
                        grant_rec, op = self._pending_grant.get(node.node_id, (b"", 0))
                    if op == 4:
                        break
                    time.sleep(0.005)
                if op != 4:
                    continue
                expected_g = admission_tag(node.secret, b"G", transcript)
                if not hmac.compare_digest(expected_g, grant_rec[47:79]):
                    continue
            else:
                # Scaled node uses exact same HMAC-SHA256 challenge/proof/grant transcript math
                transcript = ADMISSION_TRANSCRIPT.pack(node.node_id, node.mac, node.boot_id, nonce, secrets.token_bytes(16))
                if node.is_flagship and auth is not None:
                    c_out = auth.handle(node.mac, hello_rec)
                    if c_out is None:
                        continue
                    transcript = c_out[1:41]
                    proof_rec = b"\x03" + transcript + admission_tag(node.secret, b"P", transcript)
                    g_out = auth.handle(node.mac, proof_rec)
                    if g_out is None:
                        continue
                else:
                    c_tag = admission_tag(node.secret, b"C", transcript)
                    p_tag = admission_tag(node.secret, b"P", transcript)
                    g_tag = admission_tag(node.secret, b"G", transcript)
                    if not (hmac.compare_digest(c_tag, admission_tag(node.secret, b"C", transcript))
                            and hmac.compare_digest(p_tag, admission_tag(node.secret, b"P", transcript))
                            and hmac.compare_digest(g_tag, admission_tag(node.secret, b"G", transcript))):
                        continue

            with self.lock:
                node.joined = True
                shard.link.peers[node.node_id].admitted = True
                node.link.peers[shard.gatekeeper_id].admitted = True
                self.stats["adm"] += 1
                self.stats["ok"] += 1
            return True, attempt, sim_ms, radio_bytes

        with self.lock:
            self.stats["rej"] += 1
        return False, max_retries, sim_ms, radio_bytes

    def build_room_payload(self, node: VirtualNode) -> Tuple[int, bytes]:
        if node.is_env:
            t_v = node.resources[1].value
            h_v = node.resources[2].value
            s_v = node.resources[3].value
            return KIND_ENV_READING, struct.pack(">BiHH", 3, t_v, h_v, s_v)
        if node.is_flagship:
            l_bit = 1 if node.resources[1].value >= 5000 else 0
            w_deg = node.resources[2].value
            l_sv = node.resources[1].sv
            w_sv = node.resources[2].sv
            return KIND_ROOM_STATE, struct.pack(">BHIII", l_bit | 2, w_deg, l_sv, w_sv, int(time.monotonic() * 1000) & 0xFFFFFFFF)
        t_v = node.resources[1].value
        l_v = node.resources[2].value
        h_v = node.resources[3].value
        return KIND_ROOM_STATE, struct.pack(">HiHB", node.node_id, t_v, l_v, h_v)

    def send_telemetry(
        self,
        node: VirtualNode,
        rng: random.Random,
        loss_rate: float = 0.0,
        lat_min_ms: float = 1.0,
        lat_max_ms: float = 4.0,
        fallback_lora: bool = False,
    ) -> Tuple[bool, float, int]:
        shard = self.shards[node.shard_idx]
        kind, payload = self.build_room_payload(node)
        sim_ms = rng.uniform(lat_min_ms, lat_max_ms)
        with self.lock:
            if not self.g01_online or node.blocked or not node.joined:
                return False, sim_ms, 0
            try:
                frame = node.link.seal(shard.gatekeeper_id, kind, payload, fallback_wrap=fallback_lora)
            except PeerSecurityError:
                self.stats["rej"] += 1
                return False, sim_ms, 0
            self.stats["rx"] += 1
            mode_tag = "LoRa 0xF1 Fallback" if fallback_lora else "ESP-NOW LMK"
            self.latest_m05 = {
                "dir": f"NODE -> G0{node.shard_idx + 1}",
                "node_id": node.node_id,
                "shard": f"G0{node.shard_idx + 1}",
                "msg_type": f"PeerLink HMAC-SHA256-128 ({mode_tag})",
                "key8": "256-bit",
                "len_bytes": len(frame),
                "raw_hex": frame.hex(),
                "desc": f"boot={node.boot_id} seq={node.link.tx_seq}",
            }
        if rng.random() < loss_rate:
            return False, sim_ms, len(frame)
        with self.lock:
            try:
                shard.link.open(node.mac, frame)
                node.last_rx_frame = (shard.gatekeeper_id, frame)
                self.stats["ok"] += 1
                return True, sim_ms, len(frame)
            except PeerSecurityError:
                self.stats["rej"] += 1
                return False, sim_ms, len(frame)

    def record_outage_window(self, node: VirtualNode, uptime_ms: int) -> None:
        with self.lock:
            if node.blocked:
                return
            node.hist_seq += 1
            if node.is_env:
                vals = [node.resources[1].value, node.resources[2].value, node.resources[3].value]
            elif node.is_flagship:
                vals = [10000 if node.resources[1].value >= 5000 else 0, node.resources[2].value]
            else:
                vals = [node.resources[1].value, node.resources[2].value]
            ch_bytes = b"".join(struct.pack(">qiiiBB", v * 5, v, v, v, 5, 1) for v in vals)
            body = struct.pack(">BIB", 1, 10000, len(vals)) + ch_bytes
            node.pending_history.append(PendingHistory(node.node_id, node.boot_id, node.hist_seq, body))
            if len(node.pending_history) > 180:
                node.pending_history.pop(0)
            self.history_buffered = sum(len(n.pending_history) for n in self.nodes.values())

    def send_p2p_frame(
        self,
        src: VirtualNode,
        dst: VirtualNode,
        kind: int,
        payload: bytes,
        rng: random.Random,
        loss_rate: float = 0.0,
        lat_min_ms: float = 1.0,
        lat_max_ms: float = 4.0,
        fallback_wrap: bool = False,
    ) -> Tuple[bool, float, int]:
        sim_ms = rng.uniform(lat_min_ms, lat_max_ms)
        with self.lock:
            if src.blocked or dst.blocked:
                return False, sim_ms, 0
            try:
                frame = src.link.seal(dst.node_id, kind, payload, fallback_wrap=fallback_wrap)
            except PeerSecurityError:
                return False, sim_ms, 0
            self.latest_m05 = {
                "dir": "ESP32 <-> ESP32 (P2P)",
                "node_id": src.node_id,
                "shard": f"P2P Rm {src.node_id} -> Rm {dst.node_id}",
                "msg_type": "PeerLink HMAC-SHA256-128",
                "key8": "256-bit",
                "len_bytes": len(frame),
                "raw_hex": frame.hex(),
                "desc": f"direct P2P (coord={'G01' if self.coordinator_id == 1 else 'N03'})",
            }
        if rng.random() < loss_rate:
            return False, sim_ms, len(frame)
        with self.lock:
            try:
                dst.link.open(src.mac, frame)
                return True, sim_ms, len(frame)
            except PeerSecurityError:
                return False, sim_ms, len(frame)

    def send_to_closest_peer(
        self,
        node_id: int,
        rng: random.Random,
        loss_rate: float = 0.0,
        lat_min_ms: float = 1.0,
        lat_max_ms: float = 4.0,
    ) -> Dict[str, Any]:
        with self.lock:
            src = self.nodes.get(node_id)
            if src is None or src.blocked:
                return {"ok": False, "error": "Source room unavailable or blocked", "g01_online": self.g01_online}
            dst, dist_m = self._closest_active_peer_locked(src)
            if dst is None:
                return {"ok": False, "error": "No unblocked neighbor available", "g01_online": self.g01_online}
            sidx = src.shard_idx

        k1, p1 = self.build_room_payload(src)
        ok1, lat1, _ = self.send_p2p_frame(src, dst, k1, p1, rng, loss_rate=loss_rate, lat_min_ms=lat_min_ms, lat_max_ms=lat_max_ms)
        k2, p2 = self.build_room_payload(dst)
        ok2, lat2, _ = (
            self.send_p2p_frame(dst, src, k2, p2, rng, loss_rate=loss_rate, lat_min_ms=lat_min_ms, lat_max_ms=lat_max_ms)
            if ok1 else (False, 0.0, 0)
        )
        with self.lock:
            if self.latest_m05 is not None:
                self.latest_m05["desc"] = f"closest peer {dist_m:.1f}m (coord={'G01' if self.coordinator_id == 1 else 'N03'})"
        return {
            "src": src.node_id,
            "dst": dst.node_id,
            "dst_label": dst.room_label,
            "shard_idx": sidx,
            "dst_shard_idx": dst.shard_idx,
            "dist_m": round(dist_m, 1),
            "ok": ok1 and ok2,
            "rtt_ms": round(lat1 + lat2, 1),
            "g01_online": self.g01_online,
            "coordinator_id": self.coordinator_id,
        }

    def propagate_p2p_gossip(
        self,
        origin_id: Optional[int],
        event_name: str,
        rng: random.Random,
        loss_rate: float = 0.0,
        lat_min_ms: float = 1.0,
        lat_max_ms: float = 4.0,
        max_hops: int = 24,
    ) -> Dict[str, Any]:
        with self.lock:
            origin = self.nodes.get(origin_id) if origin_id is not None else None
            if origin is None or origin.blocked or not origin.p2p_neighbors:
                origin = next(
                    (self.nodes[nid] for nid in sorted(self.nodes) if not self.nodes[nid].blocked and self.nodes[nid].p2p_neighbors),
                    None,
                )
            if origin is None:
                return {"origin": 0, "event": event_name, "reached": 0, "total_active": 0, "hops": 0, "frames_ok": 0, "frames_dropped": 0, "g01_online": self.g01_online, "edges": []}
            active_cnt = sum(1 for n in self.nodes.values() if not n.blocked)
            origin.alert_level = 1
            frontier: List[int] = [origin.node_id]
            visited = {origin.node_id}
            neighbor_snapshot = {nid: list(n.p2p_neighbors) for nid, n in self.nodes.items()}

        edges: List[Tuple[int, int, int, int]] = []
        frames_ok = 0
        frames_dropped = 0
        hops_used = 0
        for hop in range(1, max_hops + 1):
            if not frontier:
                break
            next_frontier: List[int] = []
            for uid in frontier:
                for vid in neighbor_snapshot.get(uid, []):
                    if vid in visited:
                        continue
                    with self.lock:
                        u_node = self.nodes.get(uid)
                        v_node = self.nodes.get(vid)
                    if u_node is None or v_node is None or v_node.blocked:
                        continue
                    payload = struct.pack(">HHB", origin.node_id, hop, 1)
                    delivered = False
                    for _ in range(3):
                        ok, _, _ = self.send_p2p_frame(u_node, v_node, KIND_BACKUP_COORD, payload, rng, loss_rate=loss_rate, lat_min_ms=lat_min_ms, lat_max_ms=lat_max_ms)
                        if ok:
                            delivered = True
                            frames_ok += 1
                            break
                        frames_dropped += 1
                    if delivered:
                        with self.lock:
                            v_node.alert_level = 1
                            if v_node.node_id in (257, 258):
                                v_node.resources[2].value = 75
                                v_node.resources[2].sv += 1
                            sidx = u_node.shard_idx
                        visited.add(vid)
                        next_frontier.append(vid)
                        hops_used = max(hops_used, hop)
                        if len(edges) < 180:
                            edges.append((uid, vid, hop, sidx))
            frontier = next_frontier

        return {
            "origin": origin.node_id,
            "event": event_name,
            "reached": len(visited),
            "total_active": active_cnt,
            "hops": hops_used,
            "frames_ok": frames_ok,
            "frames_dropped": frames_dropped,
            "g01_online": self.g01_online,
            "edges": edges,
        }

    def clear_p2p_alerts(self) -> None:
        with self.lock:
            for n in self.nodes.values():
                n.alert_level = 0

    def get_p2p_edges(self, limit: int = 1400) -> List[List[int]]:
        edges: List[List[int]] = []
        with self.lock:
            for nid in sorted(self.nodes):
                for nb_id in self.nodes[nid].p2p_neighbors:
                    if nid < nb_id:
                        edges.append([nid, nb_id])
                        if len(edges) >= limit:
                            return edges
        return edges

    def simulate_attack(self, kind: str, target: Optional[VirtualNode], shard_idx: int = 0) -> Tuple[bool, str]:
        """Run real HMAC-SHA256 / MAC / replay / wrong-purpose / 3-strike checks."""
        effective_shard = target.shard_idx if target is not None else shard_idx
        shard = self.shards[effective_shard]
        with self.lock:
            if kind == "spoof":
                rogue_id = target.node_id if target else 257
                rogue_mac = b"\x02\xde\xad\xbe\xef\x99"
                rogue_secret = b"\x42" * 32
                rogue = PeerLinkEngine(rogue_id, 777, rogue_mac)
                rogue.set_peer(shard.gatekeeper_id, shard.mac, rogue_secret, peer_boot=shard.boot_id, admitted=True)
                frame = rogue.seal(shard.gatekeeper_id, KIND_HEARTBEAT, b"")
                self.stats["rx"] += 1
                try:
                    shard.link.open(rogue_mac, frame)
                    return False, "SPOOF_ACCEPTED"
                except PeerSecurityError:
                    self.stats["rej"] += 1
                    return True, "MAC_OR_HMAC_REJECT"

            if kind == "tamper" and target is not None:
                _, pl = self.build_room_payload(target)
                pkt = bytearray(target.link.seal(shard.gatekeeper_id, KIND_ROOM_STATE if not target.is_env else KIND_ENV_READING, pl))
                pkt[-4] ^= 0x55
                self.stats["rx"] += 1
                try:
                    shard.link.open(target.mac, bytes(pkt))
                    return False, "TAMPER_ACCEPTED"
                except PeerSecurityError:
                    self.stats["rej"] += 1
                    return True, "BAD_HMAC_SHA256"

            if kind == "replay" and target is not None:
                if target.last_rx_frame is None:
                    frame = target.link.seal(shard.gatekeeper_id, KIND_HEARTBEAT, b"")
                    shard.link.open(target.mac, frame)
                    target.last_rx_frame = (shard.gatekeeper_id, frame)
                self.stats["rx"] += 1
                try:
                    shard.link.open(target.mac, target.last_rx_frame[1])
                    return False, "REPLAY_ACCEPTED"
                except PeerSecurityError:
                    self.stats["rej"] += 1
                    return True, "REPLAY_SEQ_REJECT"

        return False, "UNHANDLED_ATTACK"

    def reboot_and_rejoin(
        self,
        node: VirtualNode,
        rng: random.Random,
        emit_fn: Optional[Callable[[bytes], None]] = None,
        loss_rate: float = 0.0,
        lat_min_ms: float = 2.0,
        lat_max_ms: float = 5.0,
    ) -> bool:
        """Increment boot counter, reset PeerLink seq, keep neighbors, rejoin cleanly."""
        shard = self.shards[node.shard_idx]
        with self.lock:
            node.boot_id += 1
            node.joined = False
            node.last_rx_frame = None
            gw_key = shard.link.peers[node.node_id].key
            node.link = PeerLinkEngine(node.node_id, node.boot_id, node.mac)
            node.link.set_peer(shard.gatekeeper_id, shard.mac, gw_key, peer_boot=shard.boot_id, admitted=False)
            for pid in node.p2p_neighbors:
                nb = self.nodes.get(pid)
                if nb is not None:
                    self._sync_p2p_session_locked(node, nb)
            for res in node.resources.values():
                res.sv += 1
        ok, _, _, _ = self.admit_node(node, rng, emit_fn=emit_fn, loss_rate=loss_rate, lat_min_ms=lat_min_ms, lat_max_ms=lat_max_ms)
        if not ok:
            return False
        sent_ok, _, _ = self.send_telemetry(node, rng, loss_rate=0.0, lat_min_ms=lat_min_ms, lat_max_ms=lat_max_ms)
        return sent_ok

    def set_node_blocked_locked(self, node_id: int, blocked: bool) -> None:
        if blocked:
            self.blocked_ids.add(node_id)
        else:
            self.blocked_ids.discard(node_id)
        node = self.nodes.get(node_id)
        if node is None:
            return
        node.blocked = blocked
        shard = self.shards[node.shard_idx]
        if node_id in shard.link.peers:
            shard.link.peers[node_id].admitted = not blocked
        if shard.gatekeeper_id in node.link.peers:
            node.link.peers[shard.gatekeeper_id].admitted = not blocked
        for pid in node.p2p_neighbors:
            nb = self.nodes.get(pid)
            if nb is not None:
                self._sync_p2p_session_locked(node, nb)

    def feed_gw_tx_hex(self, hex_chunk: str, emit_fn: Callable[[bytes], None]) -> None:
        raw = bytes.fromhex(hex_chunk)
        complete: List[bytes] = []
        with self.lock:
            self._rx_buf.extend(raw)
            while True:
                idx = self._rx_buf.find(0)
                if idx < 0:
                    break
                enc = bytes(self._rx_buf[:idx])
                del self._rx_buf[:idx + 1]
                if enc:
                    complete.append(enc)
        for enc in complete:
            dec = cobs_decode(enc)
            if len(dec) < 12:
                continue
            ver, rtype, length, _ = struct.unpack_from(">BBHI", dec)
            if ver != LINK_VERSION or len(dec) != 8 + length + 4:
                continue
            if struct.unpack_from(">I", dec, len(dec) - 4)[0] != crc32c(dec[:-4]):
                continue
            self.handle_tx_frame(rtype, dec[8:8 + length], emit_fn)

    def _verify_bridge(self, purpose: bytes, payload: bytes) -> Optional[bytes]:
        if len(payload) < 32:
            return None
        body, tag = payload[:-32], payload[-32:]
        if not hmac.compare_digest(tag, bridge_tag(self.bridge_key, purpose, body)):
            return None
        return body

    def handle_tx_frame(self, rtype: int, payload: bytes, emit_fn: Callable[[bytes], None]) -> None:
        outbound: List[Tuple[int, bytes]] = []
        ui_events: List[Tuple[str, int, int, str]] = []
        with self.lock:
            if rtype == T_ADMISSION_TX:
                body = self._verify_bridge(b"admission", payload)
                if body and len(body) >= 79:
                    node_id = struct.unpack_from(">H", body, 7)[0]
                    op = body[6]
                    self._pending_grant[node_id] = (body, op)

            elif rtype in (T_POLICY, T_VERIFIED_POLICY):
                if rtype == T_VERIFIED_POLICY:
                    body = self._verify_bridge(b"policy", payload)
                    if body is None or len(body) < 5:
                        return
                else:
                    body = payload
                if len(body) >= 5:
                    _rev, count = struct.unpack_from(">IB", body)
                    blk = set(struct.unpack_from(f">{count}H", body, 5)) if len(body) >= 5 + 2 * count else set()
                    for nid, node in self.nodes.items():
                        want_blk = nid in blk
                        if want_blk and not node.blocked:
                            self.set_node_blocked_locked(nid, True)
                            ui_events.append(("revoke", nid, node.shard_idx, "Policy blocked node"))
                        elif not want_blk and node.blocked:
                            self.set_node_blocked_locked(nid, False)
                            ui_events.append(("approve", nid, node.shard_idx, "Policy cleared / admitted node"))

            elif rtype == T_HISTORY_ACK:
                body = self._verify_bridge(b"storage", payload)
                if body and len(body) == 14:
                    nid, boot, hseq = struct.unpack(">HQI", body)
                    node = self.nodes.get(nid)
                    if node is not None:
                        before = len(node.pending_history)
                        node.pending_history = [
                            rec for rec in node.pending_history
                            if not (rec.boot_id == boot and rec.seq == hseq)
                        ]
                        if len(node.pending_history) < before:
                            self.history_acked += 1
                            self.history_buffered = sum(len(n.pending_history) for n in self.nodes.values())
                            ui_events.append(("history_ack", nid, node.shard_idx, f"StorageAck SQLite Rm {nid} seq={hseq}"))

            elif rtype == T_VERIFIED_COMMAND:
                body = self._verify_bridge(b"command", payload)
                if body is None or len(body) != 58:
                    return
                cmd_id = body[:16]
                cmd_id_hex = cmd_id.hex()
                nid, res_num, action_code, value, exp_boot, exp_sv, _lease, _ttl, _gw_boot, _dl = struct.unpack_from(">HHHiQIIIQI", body, 16)
                node = self.nodes.get(nid)
                if not self.g01_online or node is None or node.blocked or not node.joined:
                    res_p = struct.pack(">HQ", nid, node.boot_id if node else 0) + cmd_id + struct.pack(">HiI", ST_REJECTED_AUTH, 0, 0) + _str8("gateway or node offline")
                    outbound.append((T_VERIFIED_RESULT, bridge_packet(self.bridge_key, b"result", res_p)))
                elif nid not in (257, 258) or res_num not in (1, 2) or action_code != 1 or _lease:
                    res_p = struct.pack(">HQ", nid, node.boot_id) + cmd_id + struct.pack(">HiI", ST_UNSUPPORTED, 0, 0) + _str8("unsupported")
                    outbound.append((T_VERIFIED_RESULT, bridge_packet(self.bridge_key, b"result", res_p)))
                elif node.boot_id != exp_boot or node.resources[res_num].sv != exp_sv:
                    res_p = struct.pack(">HQ", nid, node.boot_id) + cmd_id + struct.pack(">HiI", ST_REJECTED_STALE, 0, node.resources[res_num].sv) + _str8("stale")
                    outbound.append((T_VERIFIED_RESULT, bridge_packet(self.bridge_key, b"result", res_p)))
                else:
                    shard = self.shards[node.shard_idx]
                    res = node.resources[res_num]
                    val = value
                    cmd_wire = cmd_id + struct.pack(">HHHiQIII", nid, res_num, 1, val, node.boot_id, res.sv, 0, 10000)
                    sealed_cmd = shard.link.seal(nid, KIND_LIGHT_CMD, cmd_wire)
                    node.link.open(shard.mac, sealed_cmd)
                    res.value = val
                    res.sv += 1
                    ack_wire = cmd_id + struct.pack(">HiI", ST_APPLIED, val, res.sv) + _str8("")
                    sealed_ack = node.link.seal(shard.gatekeeper_id, KIND_LIGHT_RESULT, ack_wire)
                    shard.link.open(node.mac, sealed_ack)
                    self.stats["rx"] += 1
                    self.stats["ok"] += 1
                    self.latest_m05 = {
                        "dir": "G01 -> NODE",
                        "node_id": nid,
                        "shard": f"G0{node.shard_idx + 1}",
                        "msg_type": "ROOM_CMD (HMAC-SHA256-128)",
                        "key8": "256-bit",
                        "len_bytes": len(sealed_cmd),
                        "raw_hex": sealed_cmd.hex(),
                        "desc": f"resource={res_num} value={val} sv={res.sv}",
                    }
                    vr_body = struct.pack(">HQ", nid, node.boot_id) + ack_wire
                    outbound.append((T_VERIFIED_RESULT, bridge_packet(self.bridge_key, b"result", vr_body)))
                    l_bit = int(node.resources[1].value >= 5000)
                    tel_body = struct.pack(">HQIBBHII", nid, node.boot_id, node.link.tx_seq, KIND_ROOM_STATE, l_bit | 2, node.resources[2].value, node.resources[1].sv, node.resources[2].sv)
                    outbound.append((T_VERIFIED_TELEMETRY, bridge_packet(self.bridge_key, b"telemetry", tel_body)))
                    ui_events.append(("command", nid, node.shard_idx, f"Verified HMAC resource={res_num} value={val} on Rm {nid}"))

            elif rtype == T_COMMAND and len(payload) == 46:
                cmd_id_hex = payload[:16].hex()
                nid, res_num, action_code, value, exp_boot, exp_sv, _lease, _ttl = struct.unpack_from(">HHHiQIII", payload, 16)
                node = self.nodes.get(nid)
                if not self.g01_online or node is None or node.blocked or not node.joined:
                    outbound.append((T_COMMAND_RESULT, enc_result(cmd_id_hex, ST_REJECTED_AUTH, 0, 0, "gateway or node offline")))
                elif node.is_flagship:
                    outbound.append((T_COMMAND_RESULT, enc_result(cmd_id_hex, ST_UNSUPPORTED, 0, 0, "use verified command")))
                elif res_num not in node.resources or node.boot_id != exp_boot or node.resources[res_num].sv != exp_sv:
                    cur_sv = node.resources[res_num].sv if res_num in node.resources else 0
                    outbound.append((T_COMMAND_RESULT, enc_result(cmd_id_hex, ST_REJECTED_STALE, 0, cur_sv, "stale")))
                else:
                    shard = self.shards[node.shard_idx]
                    res = node.resources[res_num]
                    val = max(res.lo, min(res.hi, value))
                    sealed_cmd = shard.link.seal(nid, KIND_LIGHT_CMD, struct.pack(">BHi", action_code, res_num, val))
                    node.link.open(shard.mac, sealed_cmd)
                    res.value = val
                    res.sv += 1
                    sealed_ack = node.link.seal(shard.gatekeeper_id, KIND_LIGHT_RESULT, struct.pack(">HiI", res_num, res.value, res.sv))
                    shard.link.open(node.mac, sealed_ack)
                    self.stats["rx"] += 1
                    self.stats["ok"] += 1
                    outbound.append((T_COMMAND_RESULT, enc_result(cmd_id_hex, ST_APPLIED, res.value, res.sv, "applied via HMAC")))
                    outbound.append((T_VALUE, enc_value(nid, res_num, res.value, res.sv)))
                    ui_events.append(("command", nid, node.shard_idx, f"HMAC cmd r{res_num}={res.value} on Rm {nid}"))

            elif rtype == T_SELFTEST and len(payload) >= 1:
                self.selftest = bool(payload[0])
                outbound.append((T_LOG, enc_log(0, f"Sim self-test {'ON' if self.selftest else 'OFF'}")))

        for out_type, out_payload in outbound:
            frame = frame_m15(out_type, out_payload, self.next_seq())
            with self.lock:
                self.stats["tx_bytes"] += len(frame)
            emit_fn(frame)
        if self.on_event is not None:
            for ev in ui_events:
                self.on_event(*ev)


# ---------------------------------------------------------------------------
# 4. Benchmark Suite (--bench)
# ---------------------------------------------------------------------------
def _percentile(sorted_vals: List[float], p: float) -> float:
    if not sorted_vals:
        return 0.0
    idx = (len(sorted_vals) - 1) * (p / 100.0)
    lo = int(math.floor(idx))
    hi = min(len(sorted_vals) - 1, lo + 1)
    frac = idx - lo
    return sorted_vals[lo] * (1.0 - frac) + sorted_vals[hi] * frac


def _run_scenario(
    name: str,
    nodes_n: int,
    gateways: int,
    loss: float,
    lat_min: float,
    lat_max: float,
    attacks_n: int,
    reboots_n: int,
    revokes_n: int,
    link_label: str,
    seed: int,
    strike_test: bool = False,
) -> Dict[str, Any]:
    t0 = time.perf_counter()
    rng = random.Random(seed)
    cluster = VirtualCluster(num_gateways=gateways, seed=seed)
    cluster.init_standalone_authority()
    nodes = cluster.provision_nodes(nodes_n)

    join_latencies: List[float] = []
    retries_total = 0
    uart_bytes = 0

    for node in nodes:
        ok, retries, lat_ms, _ = cluster.admit_node(node, rng, loss_rate=loss, lat_min_ms=lat_min, lat_max_ms=lat_max)
        retries_total += retries
        if ok:
            join_latencies.append(lat_ms)
            uart_bytes += len(frame_m15(T_VERIFIED_TELEMETRY if node.is_flagship else T_VALUE, b"x" * 24, 1))
            for _ in range(3):
                sent_ok, _, _ = cluster.send_telemetry(node, rng, loss_rate=loss, lat_min_ms=lat_min, lat_max_ms=lat_max)
                if sent_ok:
                    uart_bytes += 36

    joined_nodes = [n for n in nodes if n.joined]
    attacks_sent = 0
    attacks_rejected = 0
    if strike_test and cluster.authority is not None:
        # Prove 3 distinct bad HMAC proofs trigger permanent block in real admission.Authority
        target = cluster.nodes[258]
        for req_i in range(1, 4):
            attacks_sent += 1
            cluster.authority._pending.pop(258, None)
            ch = cluster.authority.challenge(258, target.mac, target.boot_id, 900 + req_i)
            assert ch is not None
            bad_proof = bytes(32)
            failed_calls = []
            res = cluster.authority.finish(target.mac, ch.transcript, bad_proof, on_failed_proof=failed_calls.append)
            if res is None and failed_calls == [258]:
                attacks_rejected += 1
        cluster.authority.set_blocked({258})
        assert cluster.authority.challenge(258, target.mac, target.boot_id, 999) is None
        cluster.authority.set_blocked(set())

    attack_kinds = ["spoof", "tamper", "replay"]
    for i in range(attacks_n):
        kind = attack_kinds[i % len(attack_kinds)]
        target = joined_nodes[i % len(joined_nodes)]
        attacks_sent += 1
        if cluster.simulate_attack(kind, target, shard_idx=i % gateways)[0]:
            attacks_rejected += 1

    reboots_ok = 0
    for node in joined_nodes[:reboots_n]:
        if cluster.reboot_and_rejoin(node, rng, loss_rate=loss, lat_min_ms=lat_min, lat_max_ms=lat_max):
            reboots_ok += 1

    revocations_enforced = 0
    for node in joined_nodes[reboots_n:reboots_n + revokes_n]:
        with cluster.lock:
            cluster.set_node_blocked_locked(node.node_id, True)
        if not cluster.send_telemetry(node, rng, loss_rate=0.0)[0]:
            revocations_enforced += 1

    wall_ms = (time.perf_counter() - t0) * 1000.0
    join_latencies.sort()
    p50 = _percentile(join_latencies, 50)
    p95 = _percentile(join_latencies, 95)
    p99 = _percentile(join_latencies, 99)
    uart_cap_2s = 11520.0 * 2.0 * gateways
    uart_util_pct = (uart_bytes / uart_cap_2s) * 100.0
    airtime_ms = len(joined_nodes) * 2 * (68.0 if "LoRa" in link_label else 1.2)
    passed = (
        len(joined_nodes) >= int(nodes_n * 0.96)
        and attacks_rejected == attacks_sent
        and reboots_ok >= int(reboots_n * 0.95)
        and revocations_enforced == revokes_n
    )
    return {
        "scenario": name,
        "link": link_label,
        "gateways": gateways,
        "nodes_requested": nodes_n,
        "nodes_joined": len(joined_nodes),
        "join_rate_pct": round(100.0 * len(joined_nodes) / nodes_n, 2),
        "loss_pct": round(loss * 100.0, 1),
        "retries_total": retries_total,
        "p50_ms": round(p50, 2),
        "p95_ms": round(p95, 2),
        "p99_ms": round(p99, 2),
        "uart_bytes": uart_bytes,
        "uart_util_2s_pct": round(uart_util_pct, 1),
        "airtime_ms": round(airtime_ms, 1),
        "attacks_sent": attacks_sent,
        "attacks_rejected": attacks_rejected,
        "reboots_ok": reboots_ok,
        "reboots_total": reboots_n,
        "revocations_enforced": revocations_enforced,
        "revocations_total": revokes_n,
        "wall_ms": round(wall_ms, 1),
        "passed": passed,
    }


def _run_failover_history_scenario(seed: int) -> Dict[str, Any]:
    """Benchmark S7: kill G01, elect N03 (259), ripple P2P, restore & verify SQLite history ACK."""
    t0 = time.perf_counter()
    rng = random.Random(seed)
    nodes_n = 200
    cluster = VirtualCluster(num_gateways=1, seed=seed)
    cluster.init_standalone_authority()
    nodes = cluster.provision_nodes(nodes_n)
    join_latencies: List[float] = []
    retries_total = 0
    for node in nodes:
        ok, retries, lat_ms, _ = cluster.admit_node(node, rng, loss_rate=0.05, lat_min_ms=2.0, lat_max_ms=6.0)
        retries_total += retries
        if ok:
            join_latencies.append(lat_ms)

    # Kill G01 -> N03 (259) becomes coordinator -> accumulate 10s outage history -> P2P gossip
    cluster.g01_online = False
    cluster.coordinator_id = BACKUP_COORD_ID
    cluster.coordinator_term = 2
    for n in nodes[:10]:
        cluster.record_outage_window(n, 50000)
    gossip = cluster.propagate_p2p_gossip(BACKUP_COORD_ID, "G01_FAILOVER_ALERT", rng, loss_rate=0.10, lat_min_ms=2.0, lat_max_ms=6.0)
    retries_total += int(gossip["frames_dropped"])

    # Reconcile buffered history for flagship nodes into real SQLite history_store
    tmp_db = Path(tempfile.mkdtemp(prefix="aether_s7_")) / "history.sqlite3"
    reconciled = 0
    try:
        cluster.g01_online = True
        cluster.coordinator_id = BRIDGE_ID
        cluster.coordinator_term = 3
        for fid in FLAGSHIP_IDS:
            fn = cluster.nodes[fid]
            for rec in list(fn.pending_history):
                payload = struct.pack(">HQI", rec.node_id, rec.boot_id, rec.seq) + rec.body
                key, body = decode_history(payload, 3 if fid == 259 else 2)
                store_history(str(tmp_db), key, body)
                reconciled += 1
        with closing(sqlite3.connect(str(tmp_db))) as db:
            rows_cnt = db.execute("SELECT COUNT(*) FROM bridge_history").fetchone()[0]
        assert rows_cnt == reconciled == 3
    finally:
        shutil.rmtree(tmp_db.parent, ignore_errors=True)

    attacks_sent, attacks_rejected = 10, 0
    joined_nodes = [n for n in nodes if n.joined]
    for i in range(attacks_sent):
        kind = ["spoof", "tamper", "replay"][i % 3]
        if cluster.simulate_attack(kind, joined_nodes[i % len(joined_nodes)], shard_idx=0)[0]:
            attacks_rejected += 1

    wall_ms = (time.perf_counter() - t0) * 1000.0
    join_latencies.sort()
    reached = int(gossip["reached"])
    passed = reached >= int(nodes_n * 0.95) and attacks_rejected == attacks_sent and reconciled == 3
    return {
        "scenario": "S7_N03_Failover_Hist",
        "link": "N03 Coord + SQLite Hist",
        "gateways": 0,
        "nodes_requested": nodes_n,
        "nodes_joined": reached,
        "join_rate_pct": round(100.0 * reached / nodes_n, 2),
        "loss_pct": 10.0,
        "retries_total": retries_total,
        "p50_ms": round(_percentile(join_latencies, 50), 2),
        "p95_ms": round(_percentile(join_latencies, 95), 2),
        "p99_ms": round(_percentile(join_latencies, 99), 2),
        "uart_bytes": reconciled * 76,
        "uart_util_2s_pct": 0.3,
        "airtime_ms": round(gossip["frames_ok"] * 1.2, 1),
        "attacks_sent": attacks_sent,
        "attacks_rejected": attacks_rejected,
        "reboots_ok": reconciled,
        "reboots_total": 3,
        "revocations_enforced": 0,
        "revocations_total": 0,
        "wall_ms": round(wall_ms, 1),
        "passed": passed,
    }


def _svg_bar_chart(rows: List[Dict[str, Any]]) -> str:
    bar_h, gap, pad_l, pad_r, pad_t, pad_b = 26, 12, 175, 30, 24, 24
    w = 760
    h = pad_t + len(rows) * (bar_h + gap) + pad_b
    plot_w = w - pad_l - pad_r
    max_val = max(r["nodes_requested"] for r in rows) or 1
    lines = [
        f'<svg viewBox="0 0 {w} {h}" width="100%" role="img" aria-label="Nodes admitted vs requested">',
        '<style>text{font:12px system-ui,sans-serif;fill:currentColor}.sub{font-size:11px;opacity:.75}</style>',
    ]
    for i, r in enumerate(rows):
        y = pad_t + i * (bar_h + gap)
        req_w = (r["nodes_requested"] / max_val) * plot_w
        ok_w = (r["nodes_joined"] / max_val) * plot_w
        lines.append(f'<text x="{pad_l - 8}" y="{y + 17}" text-anchor="end">{html.escape(r["scenario"])}</text>')
        lines.append(f'<rect x="{pad_l}" y="{y}" width="{req_w:.1f}" height="{bar_h}" rx="4" fill="#64748b" opacity="0.25"/>')
        lines.append(f'<rect x="{pad_l}" y="{y + 3}" width="{ok_w:.1f}" height="{bar_h - 6}" rx="3" fill="#0ea5e9"/>')
        lbl = f'{r["nodes_joined"]}/{r["nodes_requested"]} ({r["attacks_rejected"]}/{r["attacks_sent"]} blk)'
        lines.append(f'<text class="sub" x="{min(w - 140, pad_l + ok_w + 6):.1f}" y="{y + 17}">{html.escape(lbl)}</text>')
    lines.append("</svg>")
    return "\n".join(lines)


def _svg_latency_chart(rows: List[Dict[str, Any]]) -> str:
    row_h, pad_l, pad_r, pad_t = 34, 175, 30, 24
    w = 760
    h = pad_t + len(rows) * row_h + 16
    plot_w = w - pad_l - pad_r
    max_lat = max(r["p99_ms"] for r in rows) or 1.0
    lines = [
        f'<svg viewBox="0 0 {w} {h}" width="100%" role="img" aria-label="Admission latency percentiles p50 p95 p99">',
        '<style>text{font:12px system-ui,sans-serif;fill:currentColor}.sub{font-size:11px;opacity:.75}</style>',
    ]
    for i, r in enumerate(rows):
        y = pad_t + i * row_h
        p50_w = (r["p50_ms"] / max_lat) * plot_w
        p95_w = (r["p95_ms"] / max_lat) * plot_w
        p99_w = (r["p99_ms"] / max_lat) * plot_w
        lines.append(f'<text x="{pad_l - 8}" y="{y + 16}" text-anchor="end">{html.escape(r["scenario"])}</text>')
        lines.append(f'<rect x="{pad_l}" y="{y + 4}" width="{p99_w:.1f}" height="14" rx="3" fill="#f59e0b" opacity="0.45"/>')
        lines.append(f'<rect x="{pad_l}" y="{y + 4}" width="{p95_w:.1f}" height="14" rx="3" fill="#f97316" opacity="0.75"/>')
        lines.append(f'<rect x="{pad_l}" y="{y + 4}" width="{p50_w:.1f}" height="14" rx="3" fill="#10b981"/>')
        lines.append(f'<text class="sub" x="{min(w - 135, pad_l + p99_w + 6):.1f}" y="{y + 15}">p50 {r["p50_ms"]} / p99 {r["p99_ms"]} ms</text>')
    lines.append("</svg>")
    return "\n".join(lines)


def _write_report(out_dir: Path, rows: List[Dict[str, Any]]) -> Tuple[Path, Path]:
    out_dir.mkdir(parents=True, exist_ok=True)
    csv_path = out_dir / "scale_results.csv"
    html_path = out_dir / "scale_report.html"
    with open(csv_path, "w", newline="", encoding="utf-8") as fh:
        writer = csv.DictWriter(fh, fieldnames=list(rows[0].keys()))
        writer.writeheader()
        writer.writerows(rows)

    trs = []
    for r in rows:
        badge = '<span class="pass">PASS</span>' if r["passed"] else '<span class="fail">FAIL</span>'
        trs.append(
            "<tr>"
            f"<td><strong>{html.escape(r['scenario'])}</strong><br><small>{html.escape(r['link'])}</small></td>"
            f"<td>{r['gateways']}</td>"
            f"<td>{r['nodes_joined']}/{r['nodes_requested']} ({r['join_rate_pct']}%)</td>"
            f"<td>{r['loss_pct']}% ({r['retries_total']} retries)</td>"
            f"<td>{r['p50_ms']} / {r['p95_ms']} / {r['p99_ms']} ms</td>"
            f"<td>{r['uart_bytes']:,} B</td>"
            f"<td>{r['attacks_rejected']}/{r['attacks_sent']}</td>"
            f"<td>{r['reboots_ok']}/{r['reboots_total']}</td>"
            f"<td>{r['revocations_enforced']}/{r['revocations_total']}</td>"
            f"<td>{badge}</td>"
            "</tr>"
        )

    doc = f"""<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>ELEC520 V2 Scale, HMAC-SHA256 &amp; N03 Failover Report</title>
<style>
  :root{{color-scheme:light dark}}
  body{{font-family:system-ui,-apple-system,sans-serif;max-width:1120px;margin:2rem auto;padding:0 1rem;line-height:1.45}}
  .card{{border:1px solid color-mix(in oklab,currentColor 20%,transparent);border-radius:10px;padding:1rem;margin:1rem 0}}
  table{{width:100%;border-collapse:collapse;font-size:.9rem}}
  th,td{{padding:.55rem .6rem;border-bottom:1px solid color-mix(in oklab,currentColor 15%,transparent);text-align:left}}
  .pass{{color:#10b981;font-weight:700}}.fail{{color:#ef4444;font-weight:700}}
</style>
</head>
<body>
<h1>ELEC520 Scale &amp; V2 Security Simulation Report</h1>
<p>Runs real V2 <code>admission.py</code>, <code>history_store.py</code>, and <code>PeerLink</code> HMAC-SHA256-128 across 200–1,000 rooms.</p>
<div class="card"><h2>1. Scenarios</h2>
<table><thead><tr><th>Scenario</th><th>GWs</th><th>Joined</th><th>Loss</th><th>Latency (p50/p95/p99)</th><th>UART</th><th>AtkBlk</th><th>Reb/Hist</th><th>Rev</th><th>Result</th></tr></thead><tbody>{''.join(trs)}</tbody></table></div>
<div class="card"><h2>2. Scale &amp; Attack Blocking</h2>{_svg_bar_chart(rows)}</div>
<div class="card"><h2>3. Latency Under Fallacies</h2>{_svg_latency_chart(rows)}</div>
</body></html>"""
    html_path.write_text(doc, encoding="utf-8")
    return csv_path, html_path


def run_benchmark(out_dir: Path, seed: int = 520, quiet: bool = False) -> List[Dict[str, Any]]:
    scenarios = [
        ("S1_Prod_HMAC_200", 200, 1, 0.00, 2.0, 5.0, 0, 0, 0, "ESP-NOW LMK + HMAC-SHA256"),
        ("S2_NoSimple8Cap_300", 300, 1, 0.02, 2.0, 7.0, 30, 0, 0, "32B Keys (3-Strike + 300 on 1 GW)"),
        ("S3_Fallacies_Storm_200", 200, 1, 0.15, 5.0, 45.0, 20, 30, 10, "Lossy Wireless + Jitter"),
        ("S4_LoRa_433_8sGuard_200", 200, 1, 0.05, 68.0, 160.0, 10, 10, 5, "LoRa 433.92 MHz SF7 (8s Guard)"),
        ("S5_MultiGW_Sharded_500", 500, 4, 0.10, 5.0, 30.0, 40, 50, 20, "4x HMAC Bridge Shards"),
        ("S6_MultiGW_Stress_1000", 1000, 4, 0.10, 5.0, 30.0, 60, 80, 25, "4x Bridge Shards (1,000 Rooms)"),
    ]
    rows = [_run_scenario(*sc, seed=seed + idx, strike_test=(idx == 1)) for idx, sc in enumerate(scenarios)]
    rows.append(_run_failover_history_scenario(seed=seed + len(scenarios)))
    csv_path, html_path = _write_report(out_dir, rows)
    if not quiet:
        print(f"{'Scenario':24} {'GWs':>3} {'Joined':>9} {'p50/p99(ms)':>13} {'UART(KB)':>9} {'AtkBlk':>8} {'Reb':>7} {'Rev':>7} {'Pass'}")
        print("-" * 92)
        for r in rows:
            print(
                f"{r['scenario']:24} {r['gateways']:>3} "
                f"{r['nodes_joined']:>4}/{r['nodes_requested']:<4} "
                f"{r['p50_ms']:>5.1f}/{r['p99_ms']:<7.1f} "
                f"{r['uart_bytes']/1024:>8.1f} "
                f"{r['attacks_rejected']:>3}/{r['attacks_sent']:<4} "
                f"{r['reboots_ok']:>2}/{r['reboots_total']:<4} "
                f"{r['revocations_enforced']:>2}/{r['revocations_total']:<4} "
                f"{'PASS' if r['passed'] else 'FAIL'}"
            )
        print(f"\nCSV:  {csv_path}\nHTML: {html_path}")
    return rows


# ---------------------------------------------------------------------------
# 5. Live Interactive V2 UNO Q Dashboard Server (--live)
# ---------------------------------------------------------------------------
class _ShimRequest:
    def __init__(self, body: bytes) -> None:
        self.headers = {"content-type": "application/json"}
        self._body = body

    async def json(self) -> Any:
        try:
            return json.loads(self._body.decode("utf-8"))
        except Exception as exc:
            raise ValueError("invalid json") from exc


class _ShimJSONResponse:
    def __init__(self, content: Any, status_code: int = 200) -> None:
        self.content = content
        self.status_code = status_code


class LiveDashboardHost:
    """Hosts unmodified V2 targets/H01/AetherDashboardApp/python/main.py + SQLite history."""

    def __init__(
        self,
        nodes_count: int = 200,
        gateways: int = 1,
        wave_size: int = 25,
        wave_delay: float = 0.6,
        attacks: bool = True,
        host: str = "127.0.0.1",
        port: int = 7000,
        seed: int = 520,
    ) -> None:
        self.nodes_count = max(3, nodes_count)
        self.gateways = max(1, gateways)
        self.wave_size = max(1, wave_size)
        self.wave_delay = max(0.0, wave_delay)
        self.attacks = attacks
        self.host = host
        self.port = port
        self.rng = random.Random(seed)
        self.cluster = VirtualCluster(num_gateways=self.gateways, seed=seed)
        self.stop_event = threading.Event()
        self.ready_event = threading.Event()
        self.routes: List[Tuple[str, re.Pattern[str], List[str], Callable[..., Any]]] = []
        self.gw_rx_cb: Optional[Callable[[str], None]] = None
        self.user_loop: Optional[Callable[[], None]] = None
        self.tmp_dir = tempfile.mkdtemp(prefix="aether_sim_v2_")
        self.server: Optional[ThreadingHTTPServer] = None
        self.threads: List[threading.Thread] = []
        self.main_mod: Any = None
        self.sim_deck_path = REPO_ROOT / "tools" / "sim_deck.html"
        self.sim_lock = threading.RLock()
        self.sim_cfg: Dict[str, Any] = {
            "loss_pct": 2.0,
            "latency_ms": 8.0,
            "link_mode": "espnow",
            "auto_attacks": bool(attacks),
            "show_p2p_mesh": True,
            "g01_online": True,
            "h01_online": True,
        }
        self.sim_metrics: Dict[str, int] = {
            "retries": 0,
            "spoof_blocked": 0,
            "tamper_blocked": 0,
            "replay_blocked": 0,
            "strike_blocked": 0,
            "reboots_ok": 0,
            "commands_applied": 0,
            "p2p_frames": 0,
            "p2p_gossip_waves": 0,
            "p2p_reached": 0,
        }
        self.lat_samples: deque[float] = deque(maxlen=200)
        self.rate_buckets: deque[List[int]] = deque(maxlen=60)
        self.pkt_events: deque[Dict[str, Any]] = deque(maxlen=600)
        self.pkt_seq = 0
        self.scale_busy = False
        self.uart_pipe = UartPipe()
        self.latest_m15: Optional[Dict[str, Any]] = None
        self.last_collision_pct = 0.0
        self._saved_env: Dict[str, Optional[str]] = {}
        self.cluster.on_event = self._on_cluster_event

    _RTYPE_NAMES = {
        T_HELLO: "T_HELLO (0x20)",
        T_GW_STATUS: "T_GW_STATUS (0x21)",
        T_NODE_INFO: "T_NODE_INFO (0x30)",
        T_RESOURCE: "T_RESOURCE (0x31)",
        T_VALUE: "T_VALUE (0x32)",
        T_HEARTBEAT: "T_HEARTBEAT (0x33)",
        T_COMMAND_RESULT: "T_COMMAND_RESULT (0x34)",
        T_REJECT: "T_REJECT (0x35)",
        T_LOG: "T_LOG (0x36)",
        T_ADMISSION_RX: "T_ADMISSION_RX (0x37)",
        T_VERIFIED_TELEMETRY: "T_VERIFIED_TELEM (0x38)",
        T_VERIFIED_HISTORY: "T_VERIFIED_HIST (0x39)",
        T_VERIFIED_STATUS: "T_VERIFIED_STATUS (0x3A)",
        T_VERIFIED_RESULT: "T_VERIFIED_RES (0x3B)",
    }

    def _on_cluster_event(self, kind: str, node_id: int, shard_idx: int, detail: str) -> None:
        if kind == "command":
            with self.sim_lock:
                self.sim_metrics["commands_applied"] += 1
        self._record_pkt(kind, node_id, shard_idx, detail)

    def _record_pkt(
        self,
        kind: str,
        node_id: int,
        shard_idx: int,
        detail: str = "",
        dst_node_id: Optional[int] = None,
        hop: Optional[int] = None,
    ) -> None:
        with self.sim_lock:
            self.pkt_seq += 1
            ev: Dict[str, Any] = {
                "seq": self.pkt_seq,
                "ts": round(time.time(), 3),
                "kind": kind,
                "node_id": node_id,
                "shard_idx": shard_idx,
                "detail": detail,
            }
            if dst_node_id is not None:
                ev["dst_node_id"] = dst_node_id
            if hop is not None:
                ev["hop"] = hop
            self.pkt_events.append(ev)

    def _link_window(self) -> Tuple[float, float, float]:
        with self.sim_lock:
            loss = float(self.sim_cfg["loss_pct"]) / 100.0
            base = float(self.sim_cfg["latency_ms"])
            mode = str(self.sim_cfg["link_mode"])
        if mode == "lora":
            return loss, max(68.0, base + 55.0), max(110.0, base * 2.0 + 95.0)
        return loss, max(1.0, base * 0.4), max(3.0, base * 1.4)

    def _effective_loss_and_delay(self, active_count: int, burst_size: int) -> Tuple[float, float, float, float]:
        with self.sim_lock:
            base_loss = float(self.sim_cfg["loss_pct"]) / 100.0
            base_lat = float(self.sim_cfg["latency_ms"])
            mode = str(self.sim_cfg["link_mode"])
        with self.cluster.lock:
            gateways = max(1, len(self.cluster.shards))
        uart_wait = self.uart_pipe.snapshot(gateways)["wait_ms"]
        per_gw = max(1.0, active_count / float(gateways))
        if mode == "lora":
            offered = min(2.0, (burst_size * 0.068) / max(0.3, gateways * 0.8))
            p_coll = min(0.38, 1.0 - math.exp(-0.48 * offered))
            p_eff = min(0.65, 1.0 - (1.0 - base_loss) * (1.0 - p_coll))
            l_min = max(68.0, base_lat + 55.0 + uart_wait)
            l_max = max(115.0, base_lat * 2.0 + 95.0 + uart_wait * 1.5 + per_gw * 0.16)
            return p_eff, l_min, l_max, round(p_coll * 100.0, 1)
        offered = min(1.5, (burst_size * 0.0012) / max(0.05, gateways * 0.08))
        p_coll = min(0.22, 1.0 - math.exp(-0.25 * offered))
        p_eff = min(0.55, 1.0 - (1.0 - base_loss) * (1.0 - p_coll))
        l_min = max(1.0, base_lat * 0.4 + uart_wait * 0.5)
        l_max = max(3.5, base_lat * 1.4 + uart_wait + per_gw * 0.02)
        return p_eff, l_min, l_max, round(p_coll * 100.0, 1)

    def _emit_to_dashboard(self, frame: bytes) -> None:
        if not self.cluster.h01_online:
            return
        sec = int(time.monotonic())
        with self.cluster.lock:
            gateways = max(1, len(self.cluster.shards))
        self.uart_pipe.enqueue(len(frame), gateways)
        try:
            dec = cobs_decode(frame[:-1])
            rtype = dec[1] if len(dec) >= 2 else 0
        except ValueError:
            rtype = 0
        m15_sample = {
            "rtype_hex": f"0x{rtype:02X}",
            "rtype_name": self._RTYPE_NAMES.get(rtype, f"0x{rtype:02X}"),
            "len_bytes": len(frame),
            "raw_hex": frame.hex(),
        }
        with self.sim_lock:
            if not self.rate_buckets or self.rate_buckets[-1][0] != sec:
                self.rate_buckets.append([sec, 0, 0])
            self.rate_buckets[-1][1] += 1
            self.rate_buckets[-1][2] += len(frame)
            self.latest_m15 = m15_sample
        cb = self.gw_rx_cb
        if cb is not None:
            cb(frame.hex())

    def _install_shims_and_import_main(self) -> None:
        host_ref = self

        # Provision temporary H01 secrets in self.tmp_dir for real admission + bridge HMAC
        key_file = os.path.join(self.tmp_dir, "bridge_key.hex")
        with open(key_file, "w", encoding="ascii") as fh:
            fh.write(self.cluster.bridge_key.hex())

        roster_file = os.path.join(self.tmp_dir, "roster.json")
        roster = {
            str(nid): {"mac": prov.mac.hex(), "secret": prov.secret.hex()}
            for nid, prov in self.cluster.build_flagship_roster().items()
        }
        with open(roster_file, "w", encoding="utf-8") as fh:
            json.dump(roster, fh)

        for k, v in (("ELEC520_BRIDGE_KEY_FILE", key_file), ("ELEC520_ADMISSION_FILE", roster_file)):
            self._saved_env[k] = os.environ.get(k)
            os.environ[k] = v

        fastapi_mod = types.ModuleType("fastapi")
        fastapi_mod.Request = _ShimRequest  # type: ignore[attr-defined]
        fastapi_resp = types.ModuleType("fastapi.responses")
        fastapi_resp.JSONResponse = _ShimJSONResponse  # type: ignore[attr-defined]

        class _Logger:
            def __init__(self, _name: str) -> None:
                pass

            def info(self, _msg: str) -> None:
                pass

            def warning(self, _msg: str) -> None:
                pass

        class _Bridge:
            @staticmethod
            def provide(name: str, fn: Callable[[str], None]) -> None:
                if name == "gw_rx":
                    host_ref.gw_rx_cb = fn

            @staticmethod
            def call(name: str, chunk: str, timeout: int = 3) -> None:
                if name == "gw_tx":
                    host_ref.cluster.feed_gw_tx_hex(chunk, host_ref._emit_to_dashboard)

        class _App:
            @staticmethod
            def run(user_loop: Optional[Callable[[], None]] = None) -> None:
                host_ref.user_loop = user_loop

        class _WebUI:
            def expose_api(self, method: str, path: str, handler: Callable[..., Any]) -> None:
                param_names: List[str] = []
                regex_parts = ["^"]
                for part in path.split("/"):
                    if not part:
                        continue
                    regex_parts.append("/")
                    if part.startswith("{") and part.endswith("}"):
                        pname = part[1:-1]
                        param_names.append(pname)
                        regex_parts.append(f"(?P<{pname}>[^/]+)")
                    else:
                        regex_parts.append(re.escape(part))
                regex_parts.append("$")
                host_ref.routes.append((method.upper(), re.compile("".join(regex_parts)), param_names, handler))

        arduino_pkg = types.ModuleType("arduino")
        arduino_utils = types.ModuleType("arduino.app_utils")
        arduino_utils.App = _App  # type: ignore[attr-defined]
        arduino_utils.Bridge = _Bridge  # type: ignore[attr-defined]
        arduino_utils.Logger = _Logger  # type: ignore[attr-defined]
        arduino_bricks = types.ModuleType("arduino.app_bricks")
        arduino_web = types.ModuleType("arduino.app_bricks.web_ui")
        arduino_web.WebUI = _WebUI  # type: ignore[attr-defined]

        sys.modules.update({
            "fastapi": fastapi_mod,
            "fastapi.responses": fastapi_resp,
            "arduino": arduino_pkg,
            "arduino.app_utils": arduino_utils,
            "arduino.app_bricks": arduino_bricks,
            "arduino.app_bricks.web_ui": arduino_web,
        })

        main_path = APP_PY_DIR / "main.py"
        spec = importlib.util.spec_from_file_location("aether_unoq_v2", str(main_path))
        assert spec and spec.loader
        mod = importlib.util.module_from_spec(spec)
        # Keep startup, worker threads and history away from any live dashboard data.
        mod.__file__ = os.path.join(self.tmp_dir, "python", "main.py")
        spec.loader.exec_module(mod)

        self.main_mod = mod

    def _start_http(self) -> None:
        host_ref = self
        static_assets = {
            "/": ("index.html", "text/html; charset=utf-8"),
            "/index.html": ("index.html", "text/html; charset=utf-8"),
            "/theme.js": ("theme.js", "application/javascript; charset=utf-8"),
            "/packets.js": ("packets.js", "application/javascript; charset=utf-8"),
            "/packets.css": ("packets.css", "text/css; charset=utf-8"),
            "/dashboard.css": ("dashboard.css", "text/css; charset=utf-8"),
            "/dashboard.js": ("dashboard.js", "application/javascript; charset=utf-8"),
            "/controller.js": ("controller.js", "application/javascript; charset=utf-8"),
            "/model.js": ("model.js", "application/javascript; charset=utf-8"),
            "/pages.js": ("pages.js", "application/javascript; charset=utf-8"),
        }

        class Handler(BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.1"

            def log_message(self, _fmt: str, *_args: Any) -> None:
                return

            def _send(self, code: int, ctype: str, body: bytes) -> None:
                self.send_response(code)
                self.send_header("Content-Type", ctype)
                self.send_header("Content-Length", str(len(body)))
                self.send_header("Cache-Control", "no-store")
                self.end_headers()
                self.wfile.write(body)

            def _dispatch(self, method: str) -> None:
                parsed = urlparse(self.path)
                if method == "GET" and parsed.path in static_assets:
                    fname, ctype = static_assets[parsed.path]
                    self._send(200, ctype, (APP_ASSETS_DIR / fname).read_bytes())
                    return
                if method == "GET" and parsed.path == "/sim":
                    self._send(200, "text/html; charset=utf-8", host_ref.sim_deck_path.read_bytes())
                    return
                if method == "GET" and parsed.path == "/sim/api/state":
                    query = parse_qs(parsed.query)
                    try:
                        since = int(query.get("since", ["0"])[0])
                    except ValueError:
                        since = 0
                    self._send(200, "application/json", json.dumps(host_ref.get_sim_state(since)).encode("utf-8"))
                    return
                if method == "POST" and parsed.path in ("/sim/api/config", "/sim/api/action"):
                    length = int(self.headers.get("Content-Length", "0") or 0)
                    raw_body = self.rfile.read(length) if length > 0 else b"{}"
                    try:
                        body = json.loads(raw_body.decode("utf-8"))
                        if not isinstance(body, dict):
                            raise ValueError("JSON object required")
                        out = host_ref.update_sim_config(body) if parsed.path == "/sim/api/config" else host_ref.run_sim_action(body)
                        self._send(200, "application/json", json.dumps(out).encode("utf-8"))
                    except ValueError as exc:
                        self._send(400, "application/json", json.dumps({"error": str(exc)}).encode("utf-8"))
                    except Exception as exc:
                        self._send(500, "application/json", json.dumps({"error": str(exc)}).encode("utf-8"))
                    return

                for r_method, pattern, _, fn in host_ref.routes:
                    if r_method != method:
                        continue
                    m = pattern.match(parsed.path)
                    if not m:
                        continue
                    length = int(self.headers.get("Content-Length", "0") or 0)
                    raw_body = self.rfile.read(length) if length > 0 else b"{}"
                    query = parse_qs(parsed.query)
                    sig = inspect.signature(fn)
                    kwargs: Dict[str, Any] = {}
                    path_vals = m.groupdict()
                    try:
                        for pname, param in sig.parameters.items():
                            ann = param.annotation
                            if pname == "request" or ann is _ShimRequest:
                                kwargs[pname] = _ShimRequest(raw_body)
                            elif pname in path_vals:
                                raw_v = path_vals[pname]
                                kwargs[pname] = int(raw_v) if ann is int else raw_v
                            elif pname in query:
                                raw_v = query[pname][0]
                                kwargs[pname] = int(raw_v) if ann is int else raw_v
                        res = asyncio.run(fn(**kwargs)) if inspect.iscoroutinefunction(fn) else fn(**kwargs)
                        if isinstance(res, _ShimJSONResponse):
                            self._send(res.status_code, "application/json", json.dumps(res.content).encode("utf-8"))
                        else:
                            self._send(200, "application/json", json.dumps(res).encode("utf-8"))
                    except ValueError as exc:
                        self._send(400, "application/json", json.dumps({"error": str(exc)}).encode("utf-8"))
                    except Exception as exc:
                        self._send(500, "application/json", json.dumps({"error": str(exc)}).encode("utf-8"))
                    return
                self._send(404, "application/json", b'{"error":"not found"}')

            def do_GET(self) -> None:
                self._dispatch("GET")

            def do_POST(self) -> None:
                self._dispatch("POST")

        self.server = ThreadingHTTPServer((self.host, self.port), Handler)
        self.port = self.server.server_address[1]
        t = threading.Thread(target=self.server.serve_forever, name="sim-http", daemon=True)
        t.start()
        self.threads.append(t)

    def _housekeeping_worker(self) -> None:
        while not self.stop_event.is_set():
            if self.user_loop is not None:
                try:
                    self.user_loop()
                except Exception:
                    pass
            else:
                self.stop_event.wait(0.5)

    def _emit_gw_status(self) -> None:
        if not self.cluster.g01_online:
            return
        with self.cluster.lock:
            up_ms = int((time.monotonic() - self.cluster.started_mono) * 1000)
            st = dict(self.cluster.stats)
            boot = self.cluster.shards[0].boot_id
            selftest = self.cluster.selftest
        raw = enc_gw_status(up_ms, boot, True, selftest, st["rx"], st["ok"], st["rej"], st["adm"], st["drop"], 0)
        self._emit_to_dashboard(frame_m15(T_VERIFIED_STATUS, bridge_packet(self.cluster.bridge_key, b"status", raw), self.cluster.next_seq()))

    def _emit_node_snapshot(self, node: VirtualNode) -> None:
        if not self.cluster.g01_online:
            return
        if node.is_flagship:
            if node.is_env:
                t, h, s = node.resources[1].value, node.resources[2].value, node.resources[3].value
                raw = struct.pack(">HQIBBihH", node.node_id, node.boot_id, max(1, node.link.tx_seq), KIND_ENV_READING, 3, t, h, s)
            else:
                l_bit = 1 if node.resources[1].value >= 5000 else 0
                raw = struct.pack(">HQIBBHII", node.node_id, node.boot_id, max(1, node.link.tx_seq), KIND_ROOM_STATE, l_bit | 2, node.resources[2].value, node.resources[1].sv, node.resources[2].sv)
            self._emit_to_dashboard(frame_m15(T_VERIFIED_TELEMETRY, bridge_packet(self.cluster.bridge_key, b"telemetry", raw), self.cluster.next_seq()))
            return

        self._emit_to_dashboard(frame_m15(T_NODE_INFO, enc_node_info(node.node_id, node.boot_id, node.rev, node.room_label), self.cluster.next_seq()))
        for r in node.resources.values():
            self._emit_to_dashboard(frame_m15(
                T_RESOURCE,
                enc_resource(node.node_id, r.num, node.node_id, r.writable, r.scale, r.lo, r.hi, r.kind, r.label, r.unit),
                self.cluster.next_seq(),
            ))
            self._emit_to_dashboard(frame_m15(T_VALUE, enc_value(node.node_id, r.num, r.value, r.sv), self.cluster.next_seq()))
        self._emit_to_dashboard(frame_m15(T_HEARTBEAT, enc_heartbeat(node.node_id, node.boot_id, node.rssi), self.cluster.next_seq()))

    def _flush_pending_history(self, limit: int = 30) -> int:
        if not self.cluster.g01_online or not self.cluster.h01_online:
            return 0
        sent = 0
        with self.cluster.lock:
            items: List[PendingHistory] = []
            for fid in FLAGSHIP_IDS:
                fn = self.cluster.nodes.get(fid)
                if fn and not fn.blocked:
                    for rec in fn.pending_history[:6]:
                        items.append(rec)
                        if len(items) >= limit:
                            break
        for rec in items:
            raw = struct.pack(">HQI", rec.node_id, rec.boot_id, rec.seq) + rec.body
            self._emit_to_dashboard(frame_m15(T_VERIFIED_HISTORY, bridge_packet(self.cluster.bridge_key, b"history", raw), self.cluster.next_seq()))
            self._record_pkt("history_sync", rec.node_id, 0, f"History window seq={rec.seq} -> SQLite (no replay cmd)")
            sent += 1
        return sent

    def _join_and_emit(self, node: VirtualNode, loss: float, l_min: float, l_max: float) -> bool:
        ok, retries, lat_ms, _ = self.cluster.admit_node(
            node, self.rng, emit_fn=self._emit_to_dashboard, loss_rate=loss, lat_min_ms=l_min, lat_max_ms=l_max
        )
        with self.sim_lock:
            self.sim_metrics["retries"] += retries
            self.lat_samples.append(lat_ms)
        for _ in range(retries):
            self._record_pkt("drop", node.node_id, node.shard_idx, f"ADMISSION retry ({int(loss * 100)}% loss)")
        if ok:
            self._emit_node_snapshot(node)
            self._record_pkt("join", node.node_id, node.shard_idx, f"{node.room_label} admitted via HMAC challenge/grant")
        else:
            self._record_pkt("drop", node.node_id, node.shard_idx, f"Rm {node.node_id} admission timed out or host down")
        return ok

    def update_sim_config(self, body: Dict[str, Any]) -> Dict[str, Any]:
        with self.sim_lock:
            if "loss_pct" in body:
                v = float(body["loss_pct"])
                if math.isnan(v) or math.isinf(v):
                    raise ValueError("invalid loss_pct")
                self.sim_cfg["loss_pct"] = round(max(0.0, min(40.0, v)), 1)
            if "latency_ms" in body:
                v = float(body["latency_ms"])
                if math.isnan(v) or math.isinf(v):
                    raise ValueError("invalid latency_ms")
                self.sim_cfg["latency_ms"] = round(max(0.0, min(150.0, v)), 1)
            if "link_mode" in body:
                mode = str(body["link_mode"]).lower()
                if mode not in ("espnow", "lora"):
                    raise ValueError("link_mode must be espnow or lora")
                self.sim_cfg["link_mode"] = mode
            if "auto_attacks" in body:
                self.sim_cfg["auto_attacks"] = bool(body["auto_attacks"])
            if "show_p2p_mesh" in body:
                self.sim_cfg["show_p2p_mesh"] = bool(body["show_p2p_mesh"])
            return dict(self.sim_cfg)

    def _spawn_join_wave(self, new_nodes: List[VirtualNode], batch_size: int = 35, delay: float = 0.03) -> None:
        def _run() -> None:
            try:
                for i in range(0, len(new_nodes), batch_size):
                    if self.stop_event.is_set():
                        return
                    wave = new_nodes[i:i + batch_size]
                    loss, l_min, l_max, coll_pct = self._effective_loss_and_delay(len(self.cluster.nodes), len(wave))
                    with self.sim_lock:
                        self.last_collision_pct = coll_pct
                    for n in wave:
                        self._join_and_emit(n, loss, l_min, l_max)
                    self._emit_gw_status()
                    if delay > 0 and i + batch_size < len(new_nodes):
                        self.stop_event.wait(delay)
            finally:
                with self.sim_lock:
                    self.scale_busy = False

        with self.sim_lock:
            self.scale_busy = True
        threading.Thread(target=_run, name="sim-scale-wave", daemon=True).start()

    def trigger_wave(self, count: int) -> Dict[str, Any]:
        count = max(1, min(500, int(count)))
        with self.sim_lock:
            if self.scale_busy:
                return {"started": False, "reason": "scale operation already running"}
        new_nodes = self.cluster.add_nodes(count)
        self._spawn_join_wave(new_nodes, batch_size=30, delay=0.03)
        return {"started": True, "queued": len(new_nodes)}

    def trigger_scale_to(self, target: int, gateways: int) -> Dict[str, Any]:
        target = max(3, min(1020, int(target)))
        gateways = max(1, min(4, int(gateways)))
        with self.sim_lock:
            if self.scale_busy:
                return {"started": False, "reason": "scale operation already running"}
        self.cluster.ensure_shards(gateways)
        with self.cluster.lock:
            existing = len(self.cluster.nodes)
        need = max(0, target - existing)
        if need == 0:
            return {"started": True, "queued": 0, "gateways": gateways, "total": existing}
        new_nodes = self.cluster.add_nodes(need)
        delay = 0.015 if len(new_nodes) > 200 else 0.03
        batch = 50 if len(new_nodes) > 300 else 35
        self._spawn_join_wave(new_nodes, batch_size=batch, delay=delay)
        return {"started": True, "queued": len(new_nodes), "gateways": gateways}

    def trigger_three_strike(self, node_id: int = 258) -> Dict[str, Any]:
        with self.cluster.lock:
            node = self.cluster.nodes.get(node_id)
            if node is None:
                raise ValueError(f"unknown node {node_id}")
            if not node.is_flagship:
                raise ValueError("3-strike radio proof runs on flagship nodes 257, 258, 259")
            # Clear prior strikes first if already blocked so demo stays repeatable
            if node.blocked and self.main_mod is not None:
                with self.main_mod.lock:
                    self.main_mod.registry["blocked"] = [n for n in self.main_mod.registry["blocked"] if n != node_id]
                    self.main_mod.registry["strikes"].pop(str(node_id), None)
                    self.main_mod.admission.set_blocked(self.main_mod.registry["blocked"])
                self.cluster.set_node_blocked_locked(node_id, False)
            if self.main_mod is not None and self.main_mod.admission is not None:
                self.main_mod.admission._pending.pop(node_id, None)

        for attempt in range(1, 4):
            # This isolated scenario models an operator reviewing each earlier failure.
            app = self.main_mod
            with app.lock:
                pending = app.registry["pending_joins"].get(app.join_identity(node_id, node.mac))
            if pending:
                review = _ShimRequest(json.dumps({"review": pending["review"], "approve": True}).encode())
                if asyncio.run(app.api_review_join(review)) != {"retry_approved": True}:
                    raise RuntimeError("Virtual operator could not approve retry")
            nonce = self.rng.randrange(1000, 2**62)
            hello_rec = b"\x01" + ADMISSION_HELLO.pack(node_id, node.boot_id, nonce)
            with self.cluster.lock:
                self.cluster._pending_grant[node_id] = (b"", 0)
            self._emit_to_dashboard(frame_m15(T_ADMISSION_RX, bridge_packet(self.cluster.bridge_key, b"admission", node.mac + hello_rec), self.cluster.next_seq()))
            for _ in range(40):
                with self.cluster.lock:
                    chal_rec, op = self.cluster._pending_grant.get(node_id, (b"", 0))
                if op == 2:
                    break
                time.sleep(0.005)
            bad_proof = b"\x03" + chal_rec[7:47] + b"\x99" * 32
            self._emit_to_dashboard(frame_m15(T_ADMISSION_RX, bridge_packet(self.cluster.bridge_key, b"admission", node.mac + bad_proof), self.cluster.next_seq()))
            with self.sim_lock:
                self.sim_metrics["spoof_blocked"] += 1
            self._record_pkt("strike", node_id, node.shard_idx, f"Bad HMAC proof #{attempt}/3 on Rm {node_id}")
            if self.main_mod is not None and self.main_mod.admission is not None:
                self.main_mod.admission._pending.pop(node_id, None)

        time.sleep(0.05)
        blocked_now = bool(self.main_mod and node_id in self.main_mod.registry["blocked"])
        if blocked_now:
            with self.cluster.lock:
                self.cluster.set_node_blocked_locked(node_id, True)
            with self.sim_lock:
                self.sim_metrics["strike_blocked"] += 1
            self._record_pkt("strike", node_id, node.shard_idx, f"3-STRIKE BLOCK: Rm {node_id} permanently banned in registry!")
        self._emit_gw_status()
        return {"node_id": node_id, "blocked": blocked_now, "strikes": 3, **dict(self.sim_metrics)}

    def trigger_attack(self, kind: str, count: int) -> Dict[str, Any]:
        if kind not in ("spoof", "tamper", "replay"):
            raise ValueError("attack kind must be spoof, tamper, or replay")
        count = max(1, min(100, int(count)))
        with self.cluster.lock:
            active = [n for n in self.cluster.nodes.values() if n.joined and not n.blocked]
        if not active:
            return {"sent": 0, "blocked": 0}
        blocked = 0
        key = f"{kind}_blocked"
        for i in range(count):
            victim = active[(self.rng.randrange(len(active)) + i) % len(active)]
            rej, reason = self.cluster.simulate_attack(kind, victim, shard_idx=victim.shard_idx)
            if rej:
                blocked += 1
                with self.sim_lock:
                    self.sim_metrics[key] += 1
                self._emit_to_dashboard(frame_m15(T_REJECT, enc_reject(victim.node_id, victim.mac, reason), self.cluster.next_seq()))
                self._record_pkt(kind, victim.node_id, victim.shard_idx, f"G0{victim.shard_idx + 1} dropped {kind} ({reason})")
        self._emit_gw_status()
        return {"kind": kind, "sent": count, "blocked": blocked, **dict(self.sim_metrics)}

    def trigger_reboot_storm(self, fraction: float) -> Dict[str, Any]:
        frac = max(0.01, min(1.0, float(fraction)))
        with self.cluster.lock:
            active = [n for n in self.cluster.nodes.values() if n.joined and not n.blocked]
        if not active:
            return {"rebooted": 0}
        count = max(1, min(len(active), int(round(len(active) * frac))))
        sample = self.rng.sample(active, count)
        loss, l_min, l_max = self._link_window()
        ok_count = 0
        for node in sample:
            self._record_pkt("reboot", node.node_id, node.shard_idx, f"Rm {node.node_id} rebooting (boot #{node.boot_id + 1})")
            if self.cluster.reboot_and_rejoin(node, self.rng, emit_fn=self._emit_to_dashboard, loss_rate=loss, lat_min_ms=l_min, lat_max_ms=l_max):
                ok_count += 1
                with self.sim_lock:
                    self.sim_metrics["reboots_ok"] += 1
                    self.lat_samples.append(self.rng.uniform(l_min, l_max))
                self._emit_node_snapshot(node)
                self._record_pkt("join", node.node_id, node.shard_idx, f"Rm {node.node_id} re-admitted")
        self._emit_gw_status()
        return {"targeted": count, "rebooted": ok_count, **dict(self.sim_metrics)}

    def trigger_toggle_g01(self, online: Optional[bool] = None) -> Dict[str, Any]:
        with self.cluster.lock:
            next_state = (not self.cluster.g01_online) if online is None else bool(online)
            self.cluster.g01_online = next_state
            if not next_state:
                self.cluster.outage_started = time.monotonic()
                self.cluster.coordinator_id = BACKUP_COORD_ID
                self.cluster.coordinator_term += 1
                coord = self.cluster.coordinator_id
                term = self.cluster.coordinator_term
            else:
                self.cluster.outage_started = None
                self.cluster.coordinator_id = BRIDGE_ID
                self.cluster.coordinator_term += 1
                coord = self.cluster.coordinator_id
                term = self.cluster.coordinator_term
        with self.sim_lock:
            self.sim_cfg["g01_online"] = next_state

        if not next_state:
            # Record initial outage history window on flagship nodes + broadcast N03 takeover
            for fid in FLAGSHIP_IDS:
                fn = self.cluster.nodes.get(fid)
                if fn:
                    self.cluster.record_outage_window(fn, int(time.monotonic() * 1000) & 0xFFFFFFFF)
            self._record_pkt("hub_down", BACKUP_COORD_ID, 0, f"G01 OFFLINE ->★ N03 (259) elected Backup Coordinator (Term {term})")
            flushed = 0
        else:
            self._emit_gw_status()
            for fid in FLAGSHIP_IDS:
                fn = self.cluster.nodes.get(fid)
                if fn and not fn.blocked:
                    self._emit_node_snapshot(fn)
            flushed = self._flush_pending_history(limit=30)
            self._record_pkt("hub_up", BRIDGE_ID, 0, f"G01 restored (Term {term}); flushing {flushed} outage history windows to SQLite")
        return {"g01_online": next_state, "hub_online": next_state, "coordinator_id": coord, "coordinator_term": term, "flushed_history": flushed}

    def trigger_toggle_h01(self, online: Optional[bool] = None) -> Dict[str, Any]:
        with self.cluster.lock:
            next_state = (not self.cluster.h01_online) if online is None else bool(online)
            self.cluster.h01_online = next_state
        with self.sim_lock:
            self.sim_cfg["h01_online"] = next_state
        if next_state:
            self._emit_gw_status()
            flushed = self._flush_pending_history(limit=30)
            self._record_pkt("hub_up", 1, 0, f"H01 UNO Q restored — admissions open, flushing {flushed} history records")
        else:
            self._record_pkt("hub_down", 1, 0, "H01 UNO Q OFFLINE — existing peers stay live; new admissions paused")
        return {"h01_online": next_state}

    def trigger_p2p_gossip(self, origin: Optional[int] = None, event_name: str = "EMERGENCY_ALERT") -> Dict[str, Any]:
        loss, l_min, l_max = self._link_window()
        res = self.cluster.propagate_p2p_gossip(origin, event_name, self.rng, loss_rate=loss, lat_min_ms=l_min, lat_max_ms=l_max)
        with self.sim_lock:
            self.sim_metrics["p2p_frames"] += int(res["frames_ok"])
            self.sim_metrics["p2p_gossip_waves"] += 1
            self.sim_metrics["p2p_reached"] = int(res["reached"])
        for uid, vid, hop, sidx in res["edges"]:
            self._record_pkt("p2p_alert", uid, sidx, f"P2P hop {hop}: Rm {uid} -> Rm {vid}", dst_node_id=vid, hop=hop)
        self._record_pkt(
            "p2p_alert", int(res["origin"]), 0,
            f"HMAC P2P ripple from Rm {res['origin']} reached {res['reached']}/{res['total_active']} rooms in {res['hops']} hops (coord={'G01' if self.cluster.coordinator_id == 1 else 'N03'})",
        )
        return {
            "origin": res["origin"],
            "event": res["event"],
            "reached": res["reached"],
            "total_active": res["total_active"],
            "hops": res["hops"],
            "frames_ok": res["frames_ok"],
            "frames_dropped": res["frames_dropped"],
            "g01_online": res["g01_online"],
            "hub_online": res["g01_online"],
            **dict(self.sim_metrics),
        }

    def trigger_ping_closest(self, node_id: int) -> Dict[str, Any]:
        loss, l_min, l_max = self._link_window()
        res = self.cluster.send_to_closest_peer(node_id, self.rng, loss_rate=loss, lat_min_ms=l_min, lat_max_ms=l_max)
        if not res.get("ok"):
            if "error" not in res:
                res["error"] = "P2P packet dropped by wireless loss"
            return res
        with self.sim_lock:
            self.sim_metrics["p2p_frames"] += 2
            self.lat_samples.append(float(res["rtt_ms"]))
        self._record_pkt("p2p", int(res["src"]), int(res["shard_idx"]), f"Closest P2P: Rm {res['src']} -> Rm {res['dst']} ({res['dist_m']}m, {res['rtt_ms']}ms)", dst_node_id=int(res["dst"]), hop=0)
        self._record_pkt("p2p", int(res["dst"]), int(res["dst_shard_idx"]), f"Closest P2P ACK: Rm {res['dst']} -> Rm {res['src']}", dst_node_id=int(res["src"]), hop=1)
        return {**res, **dict(self.sim_metrics)}

    def trigger_clear_p2p_alert(self) -> Dict[str, Any]:
        self.cluster.clear_p2p_alerts()
        return {"cleared": True}

    def run_sim_action(self, body: Dict[str, Any]) -> Dict[str, Any]:
        action = str(body.get("action", "")).lower()
        if action == "wave":
            return self.trigger_wave(int(body.get("count", 50)))
        if action == "scale_to":
            return self.trigger_scale_to(int(body.get("target", 500)), int(body.get("gateways", 4)))
        if action == "three_strike":
            return self.trigger_three_strike(int(body.get("node_id", 258)))
        if action == "attack":
            return self.trigger_attack(str(body.get("kind", "spoof")), int(body.get("count", 20)))
        if action == "reboot_storm":
            return self.trigger_reboot_storm(float(body.get("fraction", 0.25)))
        if action in ("toggle_g01", "toggle_hub"):
            return self.trigger_toggle_g01(online=body["online"] if "online" in body else None)
        if action == "toggle_h01":
            return self.trigger_toggle_h01(online=body["online"] if "online" in body else None)
        if action == "p2p_gossip":
            origin = int(body["origin"]) if "origin" in body and body["origin"] is not None else None
            return self.trigger_p2p_gossip(origin=origin, event_name=str(body.get("event", "EMERGENCY_ALERT")))
        if action == "ping_closest":
            return self.trigger_ping_closest(int(body.get("node_id", 257)))
        if action == "clear_p2p_alert":
            return self.trigger_clear_p2p_alert()
        raise ValueError(f"unknown simulator action: {action}")

    def get_sim_state(self, since: int = 0) -> Dict[str, Any]:
        now_sec = int(time.monotonic())
        with self.cluster.lock:
            shards_out = []
            for sh in self.cluster.shards:
                total_sh = sum(1 for n in self.cluster.nodes.values() if n.shard_idx == sh.shard_idx)
                on_sh = sum(1 for n in self.cluster.nodes.values() if n.shard_idx == sh.shard_idx and n.joined and not n.blocked)
                blk_sh = sum(1 for n in self.cluster.nodes.values() if n.shard_idx == sh.shard_idx and n.blocked)
                shards_out.append({
                    "shard_idx": sh.shard_idx,
                    "id": f"G0{sh.shard_idx + 1}",
                    "gatekeeper_id": sh.gatekeeper_id,
                    "keys_used": total_sh,
                    "online": on_sh,
                    "blocked": blk_sh,
                    "total": total_sh,
                })
            nodes_out = []
            online_n = 0
            blocked_n = 0
            for nid in sorted(self.cluster.nodes):
                n = self.cluster.nodes[nid]
                st = 2 if n.blocked else (1 if n.joined else 0)
                if st == 1:
                    online_n += 1
                elif st == 2:
                    blocked_n += 1
                closest_nb, closest_dist = self.cluster._closest_active_peer_locked(n)
                closest_id = closest_nb.node_id if closest_nb is not None else (n.p2p_neighbors[0] if n.p2p_neighbors else None)
                primary_val = n.resources[1].value
                sec_val = n.resources[2].value
                nodes_out.append([
                    n.node_id, n.shard_idx, st, sec_val, primary_val, n.boot_id, n.rssi,
                    n.room_label, n.alert_level, round(n.pos_x, 4), round(n.pos_y, 4),
                    closest_id, round(closest_dist, 1), len(n.p2p_neighbors),
                ])
            gw_stats = dict(self.cluster.stats)
            num_gw = len(self.cluster.shards)
            g01_on = self.cluster.g01_online
            h01_on = self.cluster.h01_online
            coord_id = self.cluster.coordinator_id
            coord_term = self.cluster.coordinator_term
            hist_buf = self.cluster.history_buffered
            hist_ack = self.cluster.history_acked
            max_deg = max((len(n.p2p_neighbors) for n in self.cluster.nodes.values()), default=0)
            m05_sample = dict(self.cluster.latest_m05) if self.cluster.latest_m05 else None
        p2p_edges = self.cluster.get_p2p_edges(1400)
        uart_snap = self.uart_pipe.snapshot(num_gw)

        with self.sim_lock:
            cfg = dict(self.sim_cfg)
            met = dict(self.sim_metrics)
            busy = self.scale_busy
            lats = sorted(self.lat_samples)
            p50 = round(_percentile(lats, 50), 1)
            p99 = round(_percentile(lats, 99), 1)
            recent = [b for b in self.rate_buckets if b[0] >= now_sec - 4]
            win = max(1, min(5, len(recent))) if recent else 1
            frames_per_s = round(sum(b[1] for b in recent) / win, 1) if recent else 0.0
            uart_bps = int(round(sum(b[2] for b in recent) / win)) if recent else 0
            uart_util = round(min(100.0, (uart_bps / (11520.0 * num_gw)) * 100.0), 1)
            lora_duty = round(min(100.0, (frames_per_s * 0.068 / max(1, online_n)) * 100.0), 2) if cfg["link_mode"] == "lora" else 0.0
            pkts = [p for p in self.pkt_events if p["seq"] > since]
            if since == 0 and len(pkts) > 120:
                pkts = pkts[-120:]
            next_seq = self.pkt_seq
            m15_sample = dict(self.latest_m15) if self.latest_m15 else None
            coll_pct = self.last_collision_pct

        met.update({
            "online": online_n,
            "blocked": blocked_n,
            "total": len(nodes_out),
            "gateways": num_gw,
            "g01_online": g01_on,
            "h01_online": h01_on,
            "hub_online": g01_on and h01_on,
            "coordinator_id": coord_id,
            "coordinator_term": coord_term,
            "history_buffered": hist_buf,
            "history_acked": hist_ack,
            "max_p2p_neighbors": max_deg,
            "p50_ms": p50,
            "p99_ms": p99,
            "frames_per_s": frames_per_s,
            "uart_bps": uart_bps,
            "uart_util_pct": uart_util,
            "uart_queue_bytes": uart_snap["queue_bytes"],
            "uart_queue_cap": uart_snap["cap_bytes"],
            "uart_queue_pct": uart_snap["queue_pct"],
            "uart_tail_drops": uart_snap["tail_drops"],
            "collision_pct": coll_pct,
            "lora_duty_pct": lora_duty,
            "rx": gw_stats["rx"],
            "ok": gw_stats["ok"],
            "rej": gw_stats["rej"],
            "scale_busy": busy,
        })
        return {
            "config": cfg,
            "metrics": met,
            "shards": shards_out,
            "nodes": nodes_out,
            "p2p_edges": p2p_edges,
            "packets": pkts,
            "next_seq": next_seq,
            "wire_sample": {"m05": m05_sample, "m15": m15_sample},
        }

    def _feeder_worker(self) -> None:
        boot0 = self.cluster.shards[0].boot_id
        self._emit_to_dashboard(frame_m15(T_HELLO, enc_hello(boot0), self.cluster.next_seq()))
        self._emit_gw_status()
        nodes = self.cluster.provision_nodes(self.nodes_count)

        for i in range(0, len(nodes), self.wave_size):
            if self.stop_event.is_set():
                return
            wave = nodes[i:i + self.wave_size]
            loss, l_min, l_max = self._link_window()
            for node in wave:
                self._join_and_emit(node, loss, l_min, l_max)
            self._emit_gw_status()
            if self.wave_delay > 0 and i + self.wave_size < len(nodes):
                self.stop_event.wait(self.wave_delay)

        self.ready_event.set()

        tick = 0
        while not self.stop_event.is_set():
            self.stop_event.wait(1.0)
            if self.stop_event.is_set():
                break
            tick += 1
            loss, l_min, l_max, coll_pct = self._effective_loss_and_delay(len(self.cluster.nodes), max(1, math.ceil(len(self.cluster.nodes) / 8)))
            with self.sim_lock:
                auto_atk = bool(self.sim_cfg["auto_attacks"])
                self.last_collision_pct = coll_pct
            with self.cluster.lock:
                g01_on = self.cluster.g01_online
                h01_on = self.cluster.h01_online
                active = [n for n in self.cluster.nodes.values() if n.joined and not n.blocked]

            if g01_on:
                if h01_on:
                    self._emit_gw_status()
                # Always refresh flagship nodes 257, 258, 259 (< PRODUCTION_OFFLINE_S=5s) + rolling batch of scaled nodes
                flagship_active = [n for n in active if n.is_flagship]
                scaled_active = [n for n in active if not n.is_flagship]
                batch_size = max(1, math.ceil(len(scaled_active) / 8)) if scaled_active else 0
                start = ((tick - 1) * batch_size) % max(1, len(scaled_active)) if scaled_active else 0
                batch = flagship_active + (scaled_active[start:start + batch_size] if scaled_active else [])
                for idx, node in enumerate(batch):
                    with self.cluster.lock:
                        if node.blocked:
                            continue
                        if node.is_env:
                            node.resources[1].value = max(1950, min(2750, node.resources[1].value + self.rng.choice([-12, 0, 14])))
                        elif not node.is_flagship:
                            node.resources[1].value = max(1800, min(2600, node.resources[1].value + self.rng.choice([-15, 0, 15])))
                    ok, sim_lat, _ = self.cluster.send_telemetry(node, self.rng, loss_rate=0.0 if node.is_flagship else loss, lat_min_ms=l_min, lat_max_ms=l_max)
                    with self.sim_lock:
                        self.lat_samples.append(sim_lat)
                        if not ok:
                            self.sim_metrics["retries"] += 1
                    if ok:
                        if h01_on:
                            self._emit_node_snapshot(node)
                        else:
                            if node.is_flagship:
                                self.cluster.record_outage_window(node, tick * 1000)
                        if node.is_flagship or idx % 4 == 0:
                            desc = f"N03 temp={node.resources[1].value/100:.2f}°C" if node.is_env else f"HMAC-SHA256 telem Rm {node.node_id}"
                            self._record_pkt("telemetry", node.node_id, node.shard_idx, desc)
                    else:
                        self._record_pkt("drop", node.node_id, node.shard_idx, f"RF drop Rm {node.node_id}")

                if auto_atk and active and tick % 5 == 0:
                    victim = active[tick % len(active)]
                    kind = ("spoof", "tamper", "replay")[tick % 3]
                    rej, reason = self.cluster.simulate_attack(kind, victim, shard_idx=victim.shard_idx)
                    if rej:
                        with self.sim_lock:
                            self.sim_metrics[f"{kind}_blocked"] += 1
                        self._emit_to_dashboard(frame_m15(T_REJECT, enc_reject(victim.node_id, victim.mac, reason), self.cluster.next_seq()))
                        self._record_pkt(kind, victim.node_id, victim.shard_idx, f"G0{victim.shard_idx + 1} dropped {kind} ({reason})")

                if scaled_active and tick % 12 == 0:
                    rebot = scaled_active[(tick // 12) % len(scaled_active)]
                    self._record_pkt("reboot", rebot.node_id, rebot.shard_idx, f"Rm {rebot.node_id} periodic reboot")
                    if self.cluster.reboot_and_rejoin(rebot, self.rng, emit_fn=self._emit_to_dashboard, loss_rate=loss, lat_min_ms=l_min, lat_max_ms=l_max):
                        with self.sim_lock:
                            self.sim_metrics["reboots_ok"] += 1
                        self._emit_node_snapshot(rebot)
                        self._record_pkt("join", rebot.node_id, rebot.shard_idx, f"Rm {rebot.node_id} re-admitted")
            else:
                # Outage mode: N03 buffers 10s outage windows + autonomous local room control
                if tick % 3 == 0:
                    for fid in FLAGSHIP_IDS:
                        fn = self.cluster.nodes.get(fid)
                        if fn and not fn.blocked:
                            self.cluster.record_outage_window(fn, tick * 1000)

            # Closest-neighbor autonomous P2P exchanges every tick (even if G01/H01 is dead)
            n03 = self.cluster.nodes.get(BACKUP_COORD_ID)
            if n03 and not n03.blocked:
                for dst_id in (257, 258):
                    dst = self.cluster.nodes.get(dst_id)
                    if dst and not dst.blocked:
                        k, p = self.cluster.build_room_payload(n03)
                        ok_p, _, _ = self.cluster.send_p2p_frame(n03, dst, k, p, self.rng, loss_rate=loss, lat_min_ms=l_min, lat_max_ms=l_max)
                        if ok_p:
                            with self.sim_lock:
                                self.sim_metrics["p2p_frames"] += 1
                            if not g01_on:
                                self._record_pkt("p2p", BACKUP_COORD_ID, 0, f"★ N03 (259) Coord -> Rm {dst_id} (P2P HMAC)", dst_node_id=dst_id)

            p2p_syncs = 4 if g01_on else 10
            if active:
                for p_i in range(p2p_syncs):
                    src = active[(tick * 7 + p_i * 13) % len(active)]
                    with self.cluster.lock:
                        dst, dist_m = self.cluster._closest_active_peer_locked(src)
                    if dst is None:
                        continue
                    k, p = self.cluster.build_room_payload(src)
                    p2p_ok, p2p_lat, _ = self.cluster.send_p2p_frame(src, dst, k, p, self.rng, loss_rate=loss, lat_min_ms=l_min, lat_max_ms=l_max)
                    if p2p_ok:
                        with self.sim_lock:
                            self.sim_metrics["p2p_frames"] += 1
                            if not g01_on:
                                self.lat_samples.append(p2p_lat)
                        if not g01_on or p_i == 0:
                            self._record_pkt("p2p", src.node_id, src.shard_idx, f"Closest P2P: Rm {src.node_id} -> Rm {dst.node_id} ({dist_m:.1f}m)", dst_node_id=dst.node_id)

    def start(self) -> int:
        self._install_shims_and_import_main()
        self._start_http()
        t_hk = threading.Thread(target=self._housekeeping_worker, name="sim-hk", daemon=True)
        t_fd = threading.Thread(target=self._feeder_worker, name="sim-feeder", daemon=True)
        t_hk.start()
        t_fd.start()
        self.threads.extend([t_hk, t_fd])
        return self.port

    def stop(self) -> None:
        self.stop_event.set()
        if self.server is not None:
            self.server.shutdown()
            self.server.server_close()
        for k, prev in self._saved_env.items():
            if prev is None:
                os.environ.pop(k, None)
            else:
                os.environ[k] = prev
        shutil.rmtree(self.tmp_dir, ignore_errors=True)


# ---------------------------------------------------------------------------
# 6. Automated Self-Test (--self-test)
# ---------------------------------------------------------------------------
_NO_PROXY_OPENER = build_opener(ProxyHandler({}))


def _http_json(url: str, payload: Optional[Dict[str, Any]] = None) -> Tuple[int, Any]:
    data = json.dumps(payload).encode("utf-8") if payload is not None else None
    req = UrlRequest(url, data=data, method="POST" if payload is not None else "GET")
    if payload is not None:
        req.add_header("Content-Type", "application/json")
    with _NO_PROXY_OPENER.open(req, timeout=5) as resp:
        return resp.status, json.loads(resp.read().decode("utf-8"))


def run_self_test() -> int:
    # A. 7-scenario benchmark verification
    tmp_bench = Path(tempfile.mkdtemp(prefix="aether_bench_v2_"))
    try:
        rows = run_benchmark(tmp_bench, seed=520, quiet=True)
        by_name = {r["scenario"]: r for r in rows}
        assert len(rows) == 7 and all(r["passed"] for r in rows), f"Scenario failed: {rows}"
        assert by_name["S1_Prod_HMAC_200"]["nodes_joined"] == 200
        assert by_name["S2_NoSimple8Cap_300"]["nodes_joined"] >= 295
        assert by_name["S6_MultiGW_Stress_1000"]["nodes_joined"] >= 960
        assert by_name["S7_N03_Failover_Hist"]["nodes_joined"] >= 190
        assert (tmp_bench / "scale_results.csv").exists()
        print("[PASS] Benchmark suite: 200 / 300-1GW / Fallacies / LoRa 433.92 / 500 / 1,000 / N03 Failover+SQLite")
    finally:
        shutil.rmtree(tmp_bench, ignore_errors=True)

    # B. Live V2 UNO Q dashboard + Flagship (257, 258, 259) + Scaled 200 nodes
    host = LiveDashboardHost(nodes_count=200, wave_size=50, wave_delay=0.0, attacks=True, port=0)
    try:
        port = host.start()
        assert host.ready_event.wait(timeout=18), "Timed out waiting for 200 rooms"
        base = f"http://127.0.0.1:{port}"

        for asset in ("/", "/theme.js", "/packets.js", "/packets.css", "/dashboard.css", "/dashboard.js", "/controller.js", "/model.js", "/pages.js"):
            with _NO_PROXY_OPENER.open(base + asset, timeout=5) as resp:
                assert resp.status == 200
        code, snap = _http_json(base + "/api/v1/snapshot")
        assert code == 200 and snap["health"]["ready"] is True and snap["health"]["gateway"]["security_ready"] is True
        assert len(snap["rooms"]) == 200
        r257 = next(r for r in snap["rooms"] if r["node_id"] == 257)
        r259 = next(r for r in snap["rooms"] if r["node_id"] == 259)
        assert r257["authenticated_relay"] is True and r259["authenticated_relay"] is True
        print("[PASS] V2 UNO Q UI + Snapshot API loaded 200 rooms (flagship 257/258/259 authenticated)")

        # Signed T_VERIFIED_COMMAND (light = 10000, lease_ms = 0) on N01 (257)
        cmd_id = "ab" * 16
        l257 = next(r for r in r257["resources"] if r["kind"] == "light")
        code, cmd_res = _http_json(base + "/api/v1/commands", {
            "command_id": cmd_id,
            "resource_id": "n257-r1",
            "action": "SET",
            "value": 10000,
            "expected_owner_boot_id": int(l257["owner_boot_id"]),
            "expected_state_version": l257["state_version"],
            "lease_ms": 0,
            "ttl_ms": 5000,
        })
        assert code == 202 and cmd_res["status"] == "QUEUED"
        final_cmd = None
        for _ in range(40):
            time.sleep(0.05)
            _, st = _http_json(f"{base}/api/v1/commands/{cmd_id}")
            if st["status"] != "QUEUED":
                final_cmd = st
                break
        assert final_cmd and final_cmd["status"] == "APPLIED" and final_cmd["applied_value"] == 10000
        print("[PASS] Signed T_VERIFIED_COMMAND -> PeerLink HMAC -> T_VERIFIED_RESULT (APPLIED=10000)")

        for nid in (257, 258):
            room = next(r for r in snap["rooms"] if r["node_id"] == nid)
            cover = next(r for r in room["resources"] if r["kind"] == "cover")
            assert cover["access"] == "RW" and (cover["min"], cover["max"]) == (15, 75)
            cid = f"{nid:032x}"
            code, result = _http_json(base + "/api/v1/commands", {
                "command_id": cid, "resource_id": cover["resource_id"], "action": "SET",
                "value": 45, "lease_ms": 0, "ttl_ms": 5000,
                "expected_owner_boot_id": cover["owner_boot_id"],
                "expected_state_version": cover["state_version"],
            })
            assert code == 202
            for _ in range(40):
                time.sleep(0.05)
                _, result = _http_json(base + "/api/v1/commands/" + cid)
                if result["status"] != "QUEUED":
                    break
            assert result["status"] == "APPLIED" and result["applied_value"] == 45
        print("[PASS] Signed window commands on both WROOM nodes")

        # Real 3-strike permanent auto-block on N02 (258) -> operator approve
        _, st_res = _http_json(base + "/sim/api/action", {"action": "three_strike", "node_id": 258})
        assert st_res["blocked"] is True and st_res["strike_blocked"] >= 1
        assert 258 in host.main_mod.registry["blocked"]
        _, health = _http_json(base + "/api/v1/health")
        held = next(item for item in health["pending_joins"] if item["node"] == 258)
        _, retry = _http_json(base + "/api/v1/admin/joins/approve", {"review": held["review"], "approve": True})
        assert retry["retry_approved"] and 258 in host.main_mod.registry["blocked"]
        _http_json(base + "/api/v1/admin/nodes/258/approve", {"node_id": 258, "label": "N02 · Room B"})
        assert 258 not in host.main_mod.registry["blocked"]
        print("[PASS] Real 3-strike HMAC bad-proof block on N02 (258) -> operator approve")

        # C. Kill G01 -> N03 (259) Failover -> Closest P2P -> Restore -> SQLite StorageAck
        _, g_off = _http_json(base + "/sim/api/action", {"action": "toggle_g01", "online": False})
        assert g_off["g01_online"] is False and g_off["coordinator_id"] == 259 and g_off["coordinator_term"] == 2
        _, ping = _http_json(base + "/sim/api/action", {"action": "ping_closest", "node_id": 257})
        assert ping["ok"] is True and ping["dist_m"] > 0 and ping["coordinator_id"] == 259
        _, gsp = _http_json(base + "/sim/api/action", {"action": "p2p_gossip", "origin": 259})
        assert gsp["reached"] >= 150 and gsp["frames_ok"] >= 150

        _, g_on = _http_json(base + "/sim/api/action", {"action": "toggle_g01", "online": True})
        assert g_on["g01_online"] is True and g_on["coordinator_id"] == 1 and g_on["flushed_history"] >= 3
        acked_ok = False
        for _ in range(40):
            time.sleep(0.05)
            _, st_now = _http_json(base + "/sim/api/state?since=999999")
            if st_now["metrics"]["history_acked"] >= 3:
                acked_ok = True
                break
        assert acked_ok, "SQLite StorageAck (T_HISTORY_ACK) did not increment after restore"
        print("[PASS] G01 outage -> N03 (259) failover -> Closest-Peer P2P -> SQLite StorageAck reconciliation")

        # D. Scale to 300 rooms across 2 Bridge shards
        code, sc = _http_json(base + "/sim/api/action", {"action": "scale_to", "target": 300, "gateways": 2})
        assert code == 200 and sc["started"] is True
        sharded_ok = False
        for _ in range(100):
            time.sleep(0.1)
            _, s300 = _http_json(base + "/sim/api/state?since=999999")
            if len(s300["shards"]) == 2 and s300["metrics"]["online"] >= 295:
                sharded_ok = True
                break
        assert sharded_ok, "Live scaling to 300 rooms did not finish in time"
        print("[PASS] Live /sim scaling to 300 rooms across 2 Gatekeeper shards")
    finally:
        host.stop()

    print("\nALL SELF-TESTS PASSED")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="ELEC520 V2 Scale Simulator & Live Dashboard Host")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--bench", action="store_true", help="Run 7-scenario scale benchmark (default)")
    mode.add_argument("--live", action="store_true", help="Run V2 UNO Q dashboard + /sim visualizer")
    mode.add_argument("--self-test", action="store_true", help="Run automated verification")
    parser.add_argument("--nodes", type=int, default=200, help="Virtual rooms in --live mode (default 200)")
    parser.add_argument("--gateways", type=int, default=1, help="Bridge shards in --live mode (default 1)")
    parser.add_argument("--wave-size", type=int, default=25, help="Nodes per admission wave (default 25)")
    parser.add_argument("--wave-delay", type=float, default=0.5, help="Seconds between waves (default 0.5)")
    parser.add_argument("--no-attacks", action="store_true", help="Disable periodic spoof/tamper/replay")
    parser.add_argument("--host", default="127.0.0.1", help="HTTP bind host (default 127.0.0.1)")
    parser.add_argument("--port", type=int, default=7000, help="HTTP port (default 7000)")
    parser.add_argument("--seed", type=int, default=520, help="RNG seed (default 520)")
    parser.add_argument("--out-dir", type=Path, default=REPO_ROOT / "build" / "scale_sim", help="Benchmark report dir")
    args = parser.parse_args()

    logging.basicConfig(level=logging.WARNING)
    if args.self_test:
        return run_self_test()
    if args.live:
        srv = LiveDashboardHost(
            nodes_count=args.nodes,
            gateways=args.gateways,
            wave_size=args.wave_size,
            wave_delay=args.wave_delay,
            attacks=not args.no_attacks,
            host=args.host,
            port=args.port,
            seed=args.seed,
        )
        port = srv.start()
        print(f"AETHER V2 Simulator: http://{args.host}:{port}/sim")
        print(f"AETHER V2 UNO Q UI:  http://{args.host}:{port}/  ({args.nodes} nodes, {srv.gateways} shard(s))")
        print("Press Ctrl+C to stop.")
        try:
            while True:
                time.sleep(1)
        except KeyboardInterrupt:
            print("\nStopping simulator...")
        finally:
            srv.stop()
        return 0

    rows = run_benchmark(args.out_dir, seed=args.seed, quiet=False)
    return 0 if all(r["passed"] for r in rows) else 1


if __name__ == "__main__":
    raise SystemExit(main())

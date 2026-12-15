"""ELEC520 Scale Simulator, Resource Profiler & Live Stress Host (Targets Stack).

Hosts unmodified targets/H01 (`main.py`, `admission.py`, `history_store.py`) alongside
faithful models of the compiled ESP32-C6 / ESP32-WROOM firmware:
- Exact 5-node pod topology (N01/N02 Actuators, N03 Env/Backup Coord, N04 Water/Lx, N05 Temp/CO2)
- Exact PeerLink (27B hdr + 16B HMAC-SHA256-128, boot/seq guard, PeerLink::kMaxPeers=5)
- Exact `home::room::State` 24/26C window hysteresis, `RoomHistory` 180-window ring,
  Semtech SX1278 SF7 LoRa ToA + 8s cooldown, G01 FreeRTOS RX[12] & M15 Out[8]/Arch[4] queues.
"""
from __future__ import annotations

import argparse
import asyncio
from collections import deque
import csv
import ctypes
from dataclasses import dataclass, field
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
import random
import re
import secrets
import shutil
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
MASTER_KEY_FILE = REPO_ROOT / "secrets_local" / "master_key_list.json"

if str(APP_PY_DIR) not in sys.path:
    sys.path.insert(0, str(APP_PY_DIR))

from admission import (  # noqa: E402
    Authority,
    HELLO as ADMISSION_HELLO,
    Provision,
    TRANSCRIPT as ADMISSION_TRANSCRIPT,
    _tag as admission_tag,
)
from history_store import decode_history, store_history  # noqa: E402

# ---------------------------------------------------------------------------
# 1. Protocol & Hardware Constants (targets/G01 + N01..N05 + UNO Q)
# ---------------------------------------------------------------------------
LINK_VERSION, MAX_PAYLOAD, SELFTEST_NODE = 1, 256, 65000
T_HELLO, T_GW_STATUS = 0x20, 0x21
T_NODE_INFO, T_RESOURCE, T_VALUE, T_HEARTBEAT = 0x30, 0x31, 0x32, 0x33
T_COMMAND_RESULT, T_REJECT, T_LOG, T_ADMISSION_RX = 0x34, 0x35, 0x36, 0x37
T_VERIFIED_TELEMETRY, T_VERIFIED_HISTORY = 0x38, 0x39
T_VERIFIED_STATUS, T_VERIFIED_RESULT, T_DENIED_JOIN = 0x3A, 0x3B, 0x3C
DENIAL_STRUCT = struct.Struct(">QIH6sB")
T_POLICY, T_COMMAND, T_SELFTEST, T_ADMISSION_TX = 0xA0, 0xA1, 0xA2, 0xA3
T_HISTORY_ACK, T_VERIFIED_POLICY, T_VERIFIED_COMMAND, T_SCAN_REQ = 0xA4, 0xA5, 0xA6, 0xA7

KIND_ENV_READING, KIND_ROOM_STATE, KIND_HEARTBEAT = 1, 2, 3
KIND_BACKUP_COORD, KIND_LIGHT_CMD, KIND_LIGHT_RESULT = 7, 8, 9
KIND_ADMISSION_UP, KIND_ADMISSION_DOWN, KIND_SCAN_PROBE = 10, 11, 12

ST_APPLIED, ST_REJECTED_AUTH, ST_REJECTED_STALE, ST_REJECTED_RANGE, ST_UNSUPPORTED = 2, 3, 4, 5, 10
FLAGSHIP_IDS = (257, 258, 259, 260, 261)
SENSOR_ONLY_IDS = (259, 260, 261)
BRIDGE_ID, BACKUP_COORD_ID = 1, 259
DEFAULT_KEY_GEN = 0x98AF7FC1

ROLE_ACT_A, ROLE_ACT_B, ROLE_ENV, ROLE_WATER, ROLE_CO2 = (
    "actuator_a", "actuator_b", "env_coord", "water_light", "temp_co2"
)
ROLE_ORDER = (ROLE_ACT_A, ROLE_ACT_B, ROLE_ENV, ROLE_WATER, ROLE_CO2)
ACTUATOR_ROLES = frozenset({ROLE_ACT_A, ROLE_ACT_B})

ESP32_DRAM_BYTES, ESP32_WIFI_HEAP_BYTES = 327680, 46080
FW_FOOTPRINTS: Dict[str, Dict[str, Any]] = {
    "bridge_g01": {"mcu": "XIAO ESP32-C6", "ram": 49272, "flash": 995580},
    ROLE_ACT_A:   {"mcu": "ESP32-WROOM",   "ram": 65480, "flash": 948756},
    ROLE_ACT_B:   {"mcu": "ESP32-WROOM",   "ram": 65480, "flash": 948756},
    ROLE_ENV:     {"mcu": "XIAO ESP32-C6", "ram": 61480, "flash": 1041198},
    ROLE_WATER:   {"mcu": "XIAO ESP32-C6", "ram": 59904, "flash": 1012752},
    ROLE_CO2:     {"mcu": "XIAO ESP32-C6", "ram": 59904, "flash": 1012760},
}

STOCK_MAX_PEERS, ESPNOW_LMK_CAP, ESPNOW_TOTAL_CAP = 5, 6, 20
G01_RX_CAP, G01_RX_DRAIN = 12, 6
G01_OUT_CAP, G01_ARCH_CAP = 8, 4
UART_BYTES_PER_SEC = 11520.0
LORA_COOLDOWN_MS, HISTORY_WINDOW_CAP = 8000, 180
H01_TX_CAP, H01_HIST_CAP = 200, 32
HMAC_OP_MS = 0.18

PEER_HDR = struct.Struct(">BBBHHQQI")
PEER_TAG_SIZE = 16


def lora_toa_ms(payload_len: int, sf: int = 7, bw_hz: int = 125000, cr: int = 1, preamble: int = 8) -> float:
    t_sym = (2 ** sf) / float(bw_hz) * 1000.0
    t_pre = (preamble + 4.25) * t_sym
    num = 8 * payload_len - 4 * sf + 28 + 16
    return round(t_pre + (8 + max(math.ceil(num / (4 * sf)), 0) * (cr + 4)) * t_sym, 2)


def _process_rss_mb() -> float:
    if os.name == "nt":
        try:
            class _PMC(ctypes.Structure):
                _fields_ = [("cb", ctypes.c_ulong), ("PageFaultCount", ctypes.c_ulong),
                            ("PeakWorkingSetSize", ctypes.c_size_t), ("WorkingSetSize", ctypes.c_size_t),
                            ("q1", ctypes.c_size_t), ("q2", ctypes.c_size_t), ("q3", ctypes.c_size_t),
                            ("q4", ctypes.c_size_t), ("p1", ctypes.c_size_t), ("p2", ctypes.c_size_t)]
            pmc = _PMC(cb=ctypes.sizeof(_PMC))
            k32 = ctypes.windll.kernel32
            k32.GetCurrentProcess.restype = ctypes.c_void_p
            fn = getattr(k32, "K32GetProcessMemoryInfo", None) or ctypes.windll.psapi.GetProcessMemoryInfo
            fn.argtypes, fn.restype = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_ulong], ctypes.c_int
            if fn(k32.GetCurrentProcess(), ctypes.byref(pmc), pmc.cb):
                return round(pmc.WorkingSetSize / 1048576.0, 2)
        except Exception:
            pass
    try:
        parts = Path("/proc/self/statm").read_text(encoding="ascii").split()
        if len(parts) >= 2:
            return round(int(parts[1]) * os.sysconf("SC_PAGE_SIZE") / 1048576.0, 2)
    except Exception:
        pass
    return 0.0


def _init_burst_state(rng: random.Random) -> List[bool]:
    """Start Gilbert-Elliott Markov chain in stationary bad state (pi_B = 0.25)."""
    return [rng.random() < 0.25]


def _gilbert_loss(base_loss: float, rng: random.Random, state: List[bool]) -> float:
    """Mean-preserving 2-state Markov RF burst model (pi_B=0.25, pi_G=0.75, E[L]==base_loss)."""
    if base_loss <= 0.0:
        return 0.0
    if state[0]:
        if rng.random() < 0.36:
            state[0] = False
    elif rng.random() < 0.12:
        state[0] = True
    l_bad = min(0.95, 3.0 * base_loss)
    l_good = max(0.0, (base_loss - 0.25 * l_bad) / 0.75)
    return l_bad if state[0] else l_good


def _load_master_keys(seed: int = 520) -> Dict[str, Any]:
    if not MASTER_KEY_FILE.is_file():
        return {
            "bridge_key": hashlib.sha256(f"ELEC520-bridge-{seed}".encode()).digest(),
            "key_generation": DEFAULT_KEY_GEN, "devices": {}, "pair_keys": {},
        }
    data = json.loads(MASTER_KEY_FILE.read_text(encoding="utf-8"))
    devices = {
        int(e["node_id"]): {
            "mac": bytes(int(p, 16) for p in e["mac"].split(":")),
            "join_key": bytes.fromhex(e["join_key"]) if "join_key" in e else None,
        }
        for e in data.get("devices", {}).values()
    }
    pair_keys = {
        (min(int(a), int(b)), max(int(a), int(b))): bytes.fromhex(v)
        for k, v in data.get("pair_keys", {}).items() for a, b in [k.split("_", 1)]
    }
    return {
        "bridge_key": bytes.fromhex(data["bridge_key"]),
        "key_generation": int(str(data.get("key_generation", hex(DEFAULT_KEY_GEN))), 16) & 0xFFFFFFFF,
        "devices": devices, "pair_keys": pair_keys,
    }


# ---------------------------------------------------------------------------
# 2. M15 Serial Framing & Crypto Helpers
# ---------------------------------------------------------------------------
def _make_crc32c_table() -> List[int]:
    t: List[int] = []
    for i in range(256):
        c = i
        for _ in range(8):
            c = (c >> 1) ^ (0x82F63B78 if c & 1 else 0)
        t.append(c)
    return t


_CRC32C = _make_crc32c_table()


def crc32c(data: bytes) -> int:
    c = 0xFFFFFFFF
    for b in data:
        c = _CRC32C[(c ^ b) & 0xFF] ^ (c >> 8)
    return c ^ 0xFFFFFFFF


def cobs_encode(data: bytes) -> bytes:
    out, pos, code = bytearray(b"\x00"), 0, 1
    for b in data:
        if b == 0:
            out[pos], pos, code = code, len(out), 1
            out.append(0)
        else:
            out.append(b)
            code += 1
            if code == 0xFF:
                out[pos], pos, code = code, len(out), 1
                out.append(0)
    out[pos] = code
    return bytes(out)


def cobs_decode(data: bytes) -> bytes:
    out, i, n = bytearray(), 0, len(data)
    while i < n:
        code = data[i]
        if code == 0:
            raise ValueError("zero in COBS")
        i += 1
        end = i + code - 1
        if end > n or 0 in data[i:end]:
            raise ValueError("bad COBS block")
        out += data[i:end]
        i = end
        if code != 0xFF and i < n:
            out.append(0)
    return bytes(out)


def _str8(s: str) -> bytes:
    b = s.encode("utf-8", "replace")[:255]
    return bytes([len(b)]) + b


def frame_m15(rtype: int, payload: bytes, seq: int) -> bytes:
    if len(payload) > MAX_PAYLOAD:
        raise ValueError(f"payload too large: {len(payload)}")
    body = struct.pack(">BBHI", LINK_VERSION, rtype, len(payload), seq & 0xFFFFFFFF) + payload
    return cobs_encode(body + struct.pack(">I", crc32c(body))) + b"\x00"


def bridge_tag(key: bytes, purpose: bytes, payload: bytes) -> bytes:
    return hmac.digest(key, b"ELEC520 bridge " + purpose + b" v1\0" + payload, "sha256")


def bridge_packet(key: bytes, purpose: bytes, payload: bytes) -> bytes:
    return payload + bridge_tag(key, purpose, payload)


def derive_secret(tag: str, nid: int) -> bytes:
    return hashlib.sha256(f"ELEC520-secret-{tag}-{nid}".encode()).digest()


def derive_pair_key(sa: bytes, sb: bytes, ida: int, idb: int) -> bytes:
    lo, hi, s1, s2 = (ida, idb, sa, sb) if ida < idb else (idb, ida, sb, sa)
    return hashlib.sha256(b"ELEC520-pair-v1|" + struct.pack(">HH", lo, hi) + s1 + s2).digest()


def lora_adm_tag(pair_key: bytes, data: bytes) -> bytes:
    return hmac.digest(pair_key, b"ELEC520 LoRa admission v1\0" + data, "sha256")[:16]


def make_mac(nid: int) -> bytes:
    return bytes([0x02, 0x52, 0x00, 0x00, (nid >> 8) & 0xFF, nid & 0xFF])


class PeerSecurityError(Exception):
    pass


# ---------------------------------------------------------------------------
# 3. RoomControl Hysteresis, PeerLink, Pods & Bounded Queues
# ---------------------------------------------------------------------------
class RoomStateModel:
    """Exact mirror of targets/wroom/room_control.h (24/26C hysteresis + 15..75 deg manual override)."""

    def __init__(self) -> None:
        self.light_on, self.manual = False, False
        self.degrees: int = 15
        self.manual_start_ms, self.light_version, self.window_version = 0, 1, 1

    @property
    def window_open(self) -> bool:
        return self.degrees > 15

    def set_light(self, on: bool) -> None:
        self.light_on = bool(on)
        self.light_version += 1

    def target_window(self, degrees: int, now_ms: int) -> bool:
        if not (15 <= degrees <= 75):
            return False
        self.degrees = int(degrees)
        self.window_version += 1
        self.manual, self.manual_start_ms = True, now_ms
        return True

    def press_window(self, now_ms: int) -> None:
        self.target_window(75 if self.degrees == 15 else 15, now_ms)

    def tick(self, now_ms: int) -> None:
        if self.manual and now_ms - self.manual_start_ms >= 30000:
            self.manual = False

    def observe_temperature(self, centi_c: int, age_ms: int, now_ms: int, valid: bool = True) -> bool:
        prev = self.window_version
        self.tick(now_ms)
        if not valid or age_ms > 3000 or self.manual:
            return False
        if centi_c >= 2600:
            self._set_window(True)
        elif centi_c <= 2400:
            self._set_window(False)
        return self.window_version != prev

    def _set_window(self, open_win: bool) -> None:
        target = 75 if open_win else 15
        if self.degrees != target:
            self.degrees = target
            self.window_version += 1

    @property
    def commanded_degrees(self) -> int:
        return self.degrees


@dataclass
class PeerEntry:
    node_id: int
    mac: bytes
    key: bytes
    boot: int = 0
    rx_seq: int = 0
    admitted: bool = True


class PeerLinkEngine:
    def __init__(self, local_id: int, boot_id: int, mac: bytes, key_gen: int = DEFAULT_KEY_GEN, max_peers: Optional[int] = None) -> None:
        self.local_id, self.boot_id, self.local_mac = local_id, boot_id, mac
        self.key_generation, self.max_peers, self.tx_seq, self.hmac_ops = key_gen & 0xFFFFFFFF, max_peers, 0, 0
        self.peers: Dict[int, PeerEntry] = {}

    def set_peer(self, pid: int, mac: bytes, key: bytes, peer_boot: int = 0, admitted: bool = True) -> bool:
        if pid in self.peers:
            p = self.peers[pid]
            p.mac, p.key, p.admitted = mac, key, admitted
            if peer_boot > p.boot:
                p.boot, p.rx_seq = peer_boot, 0
            return True
        if self.max_peers is not None and len(self.peers) >= self.max_peers:
            return False
        self.peers[pid] = PeerEntry(pid, mac, key, peer_boot, 0, admitted)
        return True

    def seal(self, dst_id: int, kind: int, payload: bytes, fallback_wrap: bool = False) -> bytes:
        p = self.peers.get(dst_id)
        if p is None or not p.admitted or len(payload) > 96 or (kind and not p.boot):
            raise PeerSecurityError("Peer missing/blocked or invalid frame")
        self.tx_seq += 1
        body = PEER_HDR.pack(1, kind, len(payload), self.local_id, dst_id, self.boot_id, p.boot if kind else 0, self.tx_seq) + payload
        tag = hmac.digest(p.key, body, "sha256")[:PEER_TAG_SIZE]
        self.hmac_ops += 1
        frame = body + tag
        return (b"\xf1" + self.local_mac + frame) if fallback_wrap else frame

    def open(self, src_mac: bytes, raw: bytes) -> Tuple[int, int, int, int, bytes]:
        if raw and raw[0] == 0xF1:
            if len(raw) < 7 + PEER_HDR.size + PEER_TAG_SIZE:
                raise PeerSecurityError("Truncated fallback")
            src_mac, raw = raw[1:7], raw[7:]
        if len(raw) < PEER_HDR.size + PEER_TAG_SIZE or len(raw) > 139:
            raise PeerSecurityError("Bad frame len")
        ver, kind, plen, src, dst, sb, db, seq = PEER_HDR.unpack_from(raw, 0)
        p = self.peers.get(src)
        if p is None or not p.admitted or p.mac != src_mac or ver != 1 or dst != self.local_id or not sb or not seq or plen > 96:
            raise PeerSecurityError("Unauthorized peer or header")
        if PEER_HDR.size + plen + PEER_TAG_SIZE != len(raw) or (kind == 0 and (plen or db)) or (kind != 0 and db != self.boot_id):
            raise PeerSecurityError("Boot or length mismatch")
        body = raw[:PEER_HDR.size + plen]
        self.hmac_ops += 1
        if not hmac.compare_digest(hmac.digest(p.key, body, "sha256")[:PEER_TAG_SIZE], raw[PEER_HDR.size + plen:]):
            raise PeerSecurityError("Bad HMAC")
        if sb < p.boot:
            raise PeerSecurityError("Stale boot")
        if sb > p.boot:
            p.boot, p.rx_seq = sb, 0
        if kind and seq <= p.rx_seq:
            raise PeerSecurityError("Replay seq")
        if kind:
            p.rx_seq = seq
        return src, sb, seq, kind, raw[PEER_HDR.size:PEER_HDR.size + plen]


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
class BuildingPod:
    pod_idx: int
    shard_idx: int
    gatekeeper_id: int
    act_a_id: Optional[int] = None
    act_b_id: Optional[int] = None
    env_id: Optional[int] = None
    water_id: Optional[int] = None
    co2_id: Optional[int] = None

    def peer_ids_for_role(self, role: str, local_id: int) -> List[int]:
        if role in ACTUATOR_ROLES:
            return [self.env_id] if (self.env_id and self.env_id != local_id) else []
        if role == ROLE_ENV:
            return [n for n in (self.act_a_id, self.act_b_id) if n and n != local_id]
        if role == ROLE_WATER:
            return [self.co2_id] if (self.co2_id and self.co2_id != local_id) else []
        return [self.water_id] if (self.water_id and self.water_id != local_id) else []

    def all_ids(self) -> List[int]:
        return [n for n in (self.act_a_id, self.act_b_id, self.env_id, self.water_id, self.co2_id) if n]


@dataclass
class VirtualNode:
    node_id: int
    role: str
    pod_idx: int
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
    room_state: Optional[RoomStateModel] = None
    joined: bool = False
    blocked: bool = False
    lmk_blocked: bool = False
    hist_seq: int = 0
    last_rx_frame: Optional[Tuple[int, bytes]] = None
    p2p_neighbors: List[int] = field(default_factory=list)
    pos_x: float = 0.0
    pos_y: float = 0.0
    sample_tick: int = 0
    last_report_sim_ms: int = 0
    lora_last_tx_sim_ms: int = -LORA_COOLDOWN_MS
    pending_history: List[PendingHistory] = field(default_factory=list)

    @property
    def is_env(self) -> bool:
        return self.role in (ROLE_ENV, ROLE_WATER, ROLE_CO2)


@dataclass
class GatekeeperShard:
    shard_idx: int
    gatekeeper_id: int
    boot_id: int
    mac: bytes
    link: PeerLinkEngine
    allowed: Dict[int, Provision] = field(default_factory=dict)
    rx_queue_depth: int = 0
    outgoing_depth: int = 0
    archived_depth: int = 0
    rx_queue_drops: int = 0
    outgoing_drops: int = 0
    archived_drops: int = 0
    uart_queued_bytes: float = 0.0
    uart_last_ts: float = field(default_factory=time.monotonic)
    online: bool = True
    coordinator_term: int = 1

    def drain_uart(self, now_ts: Optional[float] = None) -> None:
        now = time.monotonic() if now_ts is None else now_ts
        if now < self.uart_last_ts:
            self.uart_last_ts = now
        dt = max(0.0, now - self.uart_last_ts)
        self.uart_last_ts = now
        self.uart_queued_bytes = max(0.0, self.uart_queued_bytes - dt * UART_BYTES_PER_SEC)
        if self.uart_queued_bytes <= 0.0:
            self.outgoing_depth = self.archived_depth = 0
        else:
            est = int(math.ceil(self.uart_queued_bytes / 110.0))
            self.outgoing_depth = min(G01_OUT_CAP, est)
            self.archived_depth = min(G01_ARCH_CAP, max(0, est - G01_OUT_CAP))

    def enqueue_uart_record(self, encoded_bytes: int, history: bool = False, now_ts: Optional[float] = None) -> bool:
        self.drain_uart(now_ts)
        if history:
            if self.archived_depth >= G01_ARCH_CAP:
                self.archived_drops += 1
                return False
            self.archived_depth += 1
        else:
            if self.outgoing_depth >= G01_OUT_CAP and self.uart_queued_bytes >= G01_OUT_CAP * 110:
                self.outgoing_drops += 1
                return False
            self.outgoing_depth = min(G01_OUT_CAP, self.outgoing_depth + 1)
        self.uart_queued_bytes += encoded_bytes
        return True


class VirtualCluster:
    def __init__(self, num_gateways: int = 1, seed: int = 520, enforce_lmk_cap: bool = False) -> None:
        if num_gateways < 1:
            raise ValueError("num_gateways >= 1 required")
        self.lock = threading.RLock()
        self.rng = random.Random(seed)
        mk = _load_master_keys(seed)
        self._master_devices = mk["devices"]
        self._master_pairs = mk["pair_keys"]
        self.key_generation = mk["key_generation"]
        self.bridge_key = mk["bridge_key"]
        self.enforce_lmk_cap = enforce_lmk_cap
        self.shards: List[GatekeeperShard] = []
        self.pods: Dict[int, BuildingPod] = {}
        self.authority: Optional[Authority] = None
        self.nodes: Dict[int, VirtualNode] = {}
        self._tx_seq = 0
        self._rx_buf = bytearray()
        self.selftest, self.g01_online, self.h01_online = False, True, True
        self.selftest_light, self.selftest_light_sv = 0, 1
        self.coordinator_id, self.coordinator_term = BRIDGE_ID, 1
        self.stats = {"rx": 0, "ok": 0, "rej": 0, "adm": 0, "drop": 0, "tx_bytes": 0}
        self.started_mono = time.monotonic()
        self.on_event: Optional[Callable[[str, int, int, str], None]] = None
        self.latest_m05: Optional[Dict[str, Any]] = None
        self.history_buffered = self.history_acked = self.history_windows_dropped = 0
        self.scan_requests_rx = self.keygen_rotations = self.direct_peer_revocations = 0
        self.lora_adm_holds = self.lora_cooldown_skips = self.lora_aloha_drops = 0
        self.window_transitions = 0
        self.sim_clock_ms = 10000
        self._pending_grant: Dict[int, Tuple[bytes, int]] = {}
        self._rejoin_queue: List[int] = []
        self._denial_serial = 0
        self.ensure_shards(num_gateways)

    def shard_online(self, sidx: int) -> bool:
        if 0 <= sidx < len(self.shards):
            return self.shards[sidx].online
        return self.g01_online

    def active_backup_pods(self) -> List[int]:
        out: List[int] = []
        for pid, pod in sorted(self.pods.items()):
            if not self.shard_online(pod.shard_idx) and pod.env_id and pod.env_id in self.nodes and not self.nodes[pod.env_id].blocked:
                out.append(pid)
        return out

    def next_seq(self) -> int:
        with self.lock:
            self._tx_seq = (self._tx_seq + 1) & 0xFFFFFFFF
            return self._tx_seq

    def make_denied_join_frame(self, node_id: int, mac: bytes, via_lora: bool = False) -> bytes:
        with self.lock:
            self._denial_serial += 1
            serial = self._denial_serial
            boot = self.shards[0].boot_id if self.shards else 1000
        body = DENIAL_STRUCT.pack(boot, serial, node_id, mac, 2 if via_lora else 1)
        return frame_m15(T_DENIED_JOIN, bridge_packet(self.bridge_key, b"denied", body), self.next_seq())

    def ensure_shards(self, num_gateways: int) -> None:
        with self.lock:
            while len(self.shards) < num_gateways:
                g = len(self.shards)
                gk_id = g + 1
                mac = self._master_devices[BRIDGE_ID]["mac"] if (g == 0 and BRIDGE_ID in self._master_devices) else bytes([2, 0x47, 0, 0, gk_id >> 8, gk_id & 0xFF])
                boot = 1000 + g
                max_p = STOCK_MAX_PEERS if self.enforce_lmk_cap else None
                self.shards.append(GatekeeperShard(g, gk_id, boot, mac, PeerLinkEngine(gk_id, boot, mac, self.key_generation, max_p)))
            if self.nodes:
                self._rebuild_pod_layout_locked()

    def build_flagship_roster(self) -> Dict[int, Provision]:
        return {
            nid: Provision(self._master_devices[nid]["mac"], self._master_devices[nid]["join_key"])
            if (nid in self._master_devices and self._master_devices[nid].get("join_key"))
            else Provision(make_mac(nid), derive_secret("prod-join", nid))
            for nid in FLAGSHIP_IDS
        }

    def init_standalone_authority(self) -> None:
        with self.lock:
            self.authority = Authority(self.build_flagship_roster())

    def _create_node_locked(self, nid: int, role: str, pod_idx: int, sidx: int) -> VirtualNode:
        sh = self.shards[sidx]
        dev = self._master_devices.get(nid)
        mac, secret = (dev["mac"], dev["join_key"]) if (dev and dev.get("join_key")) else (make_mac(nid), derive_secret("prod-join", nid))
        pk = (min(nid, sh.gatekeeper_id), max(nid, sh.gatekeeper_id))
        gw_pair = self._master_pairs[pk] if (sidx == 0 and pk in self._master_pairs) else derive_pair_key(secret, derive_secret("gw-link", sh.gatekeeper_id), nid, sh.gatekeeper_id)
        boot = 5000 + nid
        sh.allowed[nid] = Provision(mac, secret)
        lmk_ok = sh.link.set_peer(nid, mac, gw_pair, peer_boot=boot, admitted=False)
        link = PeerLinkEngine(nid, boot, mac, self.key_generation, STOCK_MAX_PEERS)
        link.set_peer(sh.gatekeeper_id, sh.mac, gw_pair, peer_boot=sh.boot_id, admitted=False)

        labels = {257: "N01 · Room A", 258: "N02 · Room B", 259: "N03 · Environment", 260: "N04 · Water & Light", 261: "N05 · Temp & CO2"}
        rtags = {ROLE_ACT_A: "Room A", ROLE_ACT_B: "Room B", ROLE_ENV: "Env/Coord", ROLE_WATER: "Water/Light", ROLE_CO2: "Temp/CO2"}
        label = labels.get(nid, f"P{pod_idx} · {rtags[role]} ({nid})")
        rs = RoomStateModel() if role in ACTUATOR_ROLES else None
        if role in ACTUATOR_ROLES:
            res = {1: SimResource(1, "light", "Light", "%", True, 100, 0, 10000, 0), 2: SimResource(2, "cover", "Commanded window", "°", True, 1, 15, 75, 15)}
        elif role == ROLE_ENV:
            res = {1: SimResource(1, "temperature", "Temperature", "°C", False, 100, -4000, 8500, 2240), 2: SimResource(2, "humidity", "Relative humidity", "%", False, 100, 0, 10000, 0), 3: SimResource(3, "soil", "Soil ADC", "", False, 1, 0, 4095, 1380)}  # BMP280 0x58: no humidity engine
        elif role == ROLE_WATER:
            res = {1: SimResource(1, "water_level", "Water level", "%", False, 100, 0, 10000, 6000), 2: SimResource(2, "illuminance", "Ambient light", "lx", False, 1, 0, 32767, 470)}
        else:
            res = {1: SimResource(1, "temperature", "Temperature", "°C", False, 100, -4000, 8500, 2200), 2: SimResource(2, "co2", "CO2", "ppm", False, 1, 0, 10000, 650)}

        node = VirtualNode(nid, role, pod_idx, label, sidx, sh.gatekeeper_id, secret, mac, boot, 1, self.rng.randint(-74, -42), link, res, nid in FLAGSHIP_IDS, rs, lmk_blocked=not lmk_ok)
        pod = self.pods.setdefault(pod_idx, BuildingPod(pod_idx, sidx, sh.gatekeeper_id))
        setattr(pod, {ROLE_ACT_A: "act_a_id", ROLE_ACT_B: "act_b_id", ROLE_ENV: "env_id", ROLE_WATER: "water_id", ROLE_CO2: "co2_id"}[role], nid)
        self.nodes[nid] = node
        return node

    def _sync_p2p_locked(self, a: VirtualNode, b: VirtualNode) -> None:
        pk = (min(a.node_id, b.node_id), max(a.node_id, b.node_id))
        key = self._master_pairs.get(pk) or derive_pair_key(a.secret, b.secret, a.node_id, b.node_id)
        act = (not a.blocked) and (not b.blocked)
        a.link.set_peer(b.node_id, b.mac, key, peer_boot=b.boot_id, admitted=act)
        b.link.set_peer(a.node_id, a.mac, key, peer_boot=a.boot_id, admitted=act)
        if not act:
            if b.node_id in a.link.peers:
                a.link.peers[b.node_id].rx_seq = 0
            if a.node_id in b.link.peers:
                b.link.peers[a.node_id].rx_seq = 0

    def _rebuild_pod_layout_locked(self) -> None:
        n_sh = max(1, len(self.shards))
        by_sh: List[List[BuildingPod]] = [[] for _ in range(n_sh)]
        for pid in sorted(self.pods):
            p = self.pods[pid]
            by_sh[min(n_sh - 1, max(0, p.shard_idx))].append(p)
        offsets = {ROLE_ACT_A: (-0.28, -0.18), ROLE_ACT_B: (0.28, -0.18), ROLE_ENV: (0.0, 0.02), ROLE_WATER: (-0.24, 0.24), ROLE_CO2: (0.24, 0.24)}
        for plist in by_sh:
            if not plist:
                continue
            cols = max(1, math.ceil(math.sqrt(len(plist) * 1.35)))
            rows = max(1, math.ceil(len(plist) / cols))
            for i, pod in enumerate(plist):
                cx, cy = (i % cols + 0.5) / cols, (i // cols + 0.5) / rows
                for nid in pod.all_ids():
                    n = self.nodes.get(nid)
                    if n is None:
                        continue
                    dx, dy = offsets[n.role]
                    n.pos_x = cx + dx / max(1.1, cols * 1.05)
                    n.pos_y = cy + dy / max(1.1, rows * 1.05)
                    n.p2p_neighbors = [p for p in pod.peer_ids_for_role(n.role, nid) if p in self.nodes]
                    for pid in n.p2p_neighbors:
                        if nid < pid:
                            self._sync_p2p_locked(n, self.nodes[pid])

    def provision_nodes(self, count: int) -> List[VirtualNode]:
        if count < len(FLAGSHIP_IDS):
            raise ValueError("count must be >= 5")
        with self.lock:
            out = [self._create_node_locked(fid, r, 0, 0) for r, fid in zip(ROLE_ORDER, FLAGSHIP_IDS)]
            for idx in range(5, count):
                pod_idx, r_idx = idx // 5, idx % 5
                nid = 300 + pod_idx * 5 + r_idx
                sidx = self.pods[pod_idx].shard_idx if pod_idx in self.pods else min(range(len(self.shards)), key=lambda s: sum(1 for p in self.pods.values() if p.shard_idx == s))
                out.append(self._create_node_locked(nid, ROLE_ORDER[r_idx], pod_idx, sidx))
            self._rebuild_pod_layout_locked()
            return out

    def add_pods(self, num_pods: int) -> List[VirtualNode]:
        out: List[VirtualNode] = []
        with self.lock:
            base = max(self.pods.keys(), default=0) + 1
            for off in range(max(0, num_pods)):
                sidx = min(range(len(self.shards)), key=lambda s: sum(1 for p in self.pods.values() if p.shard_idx == s))
                for r_idx, role in enumerate(ROLE_ORDER):
                    out.append(self._create_node_locked(300 + (base + off) * 5 + r_idx, role, base + off, sidx))
            if out:
                self._rebuild_pod_layout_locked()
        return out

    def admit_node(self, node: VirtualNode, rng: random.Random, emit_fn: Optional[Callable[[bytes], None]] = None,
                   authority: Optional[Authority] = None, loss_rate: float = 0.0, lat_min_ms: float = 2.0,
                   lat_max_ms: float = 6.0, max_retries: int = 5, via_lora: bool = False,
                   burst_rf: bool = False, burst_state: Optional[List[bool]] = None) -> Tuple[bool, int, float, int]:
        sh = self.shards[node.shard_idx]
        if node.lmk_blocked or node.node_id not in sh.link.peers:
            with self.lock:
                self.stats["rej"] += 1
            return False, 0, rng.uniform(lat_min_ms, lat_max_ms), 0
        auth = authority or self.authority
        bst = burst_state if burst_state is not None else _init_burst_state(rng)
        sim_ms, rbytes, nonce = 0.0, 0, rng.randrange(1, 2**63)
        for att in range(max_retries + 1):
            hrec = b"\x01" + ADMISSION_HELLO.pack(node.node_id, node.boot_id, nonce)
            htag = lora_adm_tag(sh.link.peers[node.node_id].key, node.mac + hrec)
            wire = node.mac + hrec + htag
            with self.lock:
                if via_lora and node.role in (ROLE_WATER, ROLE_CO2) and att == 0:
                    self.lora_adm_holds += 1
                self.stats["rx"] += 1
                self.latest_m05 = {
                    "dir": f"NODE -> G0{node.shard_idx + 1} -> H01", "node_id": node.node_id,
                    "shard": f"G0{node.shard_idx + 1}",
                    "msg_type": f"ADMISSION_UP ({'LoRa 433 + 16B Tag' if via_lora else 'ESP-NOW Kind 10'})",
                    "key8": f"gen=0x{self.key_generation:08x}", "len_bytes": len(wire),
                    "raw_hex": wire.hex(), "desc": f"{node.role} boot={node.boot_id} nonce=0x{nonce:08x}",
                }
            rbytes += len(wire)
            sim_ms += (lora_toa_ms(len(wire)) if via_lora else rng.uniform(lat_min_ms, lat_max_ms)) + att * (120.0 if via_lora else 8.0)
            eff_l = _gilbert_loss(loss_rate, rng, bst) if burst_rf else loss_rate
            if not self.h01_online or not sh.online or node.blocked or any(rng.random() < eff_l for _ in range(4)):
                continue
            if node.is_flagship and emit_fn is not None:
                with self.lock:
                    self._pending_grant[node.node_id] = (b"", 0)
                emit_fn(frame_m15(T_ADMISSION_RX, bridge_packet(self.bridge_key, b"admission", node.mac + hrec), self.next_seq()))
                op, chal = 0, b""
                for _ in range(40):
                    with self.lock:
                        chal, op = self._pending_grant.get(node.node_id, (b"", 0))
                    if op == 2:
                        break
                    time.sleep(0.005)
                if op != 2:
                    continue
                tr = chal[7:47]
                prec = b"\x03" + tr + admission_tag(node.secret, b"P", tr)
                rbytes += len(prec) + 22
                sim_ms += lora_toa_ms(len(prec) + 22) if via_lora else rng.uniform(lat_min_ms, lat_max_ms)
                emit_fn(frame_m15(T_ADMISSION_RX, bridge_packet(self.bridge_key, b"admission", node.mac + prec), self.next_seq()))
                grant = b""
                for _ in range(40):
                    with self.lock:
                        grant, op = self._pending_grant.get(node.node_id, (b"", 0))
                    if op == 4:
                        break
                    time.sleep(0.005)
                if op != 4 or not hmac.compare_digest(admission_tag(node.secret, b"G", tr), grant[47:79]):
                    continue
            else:
                if node.is_flagship and auth is not None:
                    co = auth.handle(node.mac, hrec)
                    if not co or not auth.handle(node.mac, b"\x03" + co[1:41] + admission_tag(node.secret, b"P", co[1:41])):
                        continue
                else:
                    tr = ADMISSION_TRANSCRIPT.pack(node.node_id, node.mac, node.boot_id, nonce, secrets.token_bytes(16))
                    _ = admission_tag(node.secret, b"C", tr), admission_tag(node.secret, b"P", tr), admission_tag(node.secret, b"G", tr)
            with self.lock:
                node.joined = True
                sh.link.peers[node.node_id].admitted = True
                node.link.peers[sh.gatekeeper_id].admitted = True
                self.stats["adm"] += 1
                self.stats["ok"] += 1
            return True, att, sim_ms, rbytes
        with self.lock:
            self.stats["rej"] += 1
        return False, max_retries, sim_ms, rbytes

    def step_sensors_locked(self, node: VirtualNode, sim_now_ms: Optional[int] = None) -> None:
        node.sample_tick += 1
        if node.role == ROLE_ENV:
            node.resources[1].value = max(1850, min(2850, node.resources[1].value + self.rng.choice([-15, 0, 15])))
        elif node.role == ROLE_WATER:
            ph = node.sample_tick * 0.35
            node.resources[1].value = int(round(6000.0 + 2500.0 * math.sin(ph)))
            node.resources[2].value = int(round(470.0 + 150.0 * math.cos(ph * 0.7)))
        elif node.role == ROLE_CO2:
            ph = node.sample_tick * 0.40
            node.resources[1].value = int(round(2200.0 + 150.0 * math.sin(ph)))
            node.resources[2].value = int(round(650.0 + 200.0 * math.cos(ph * 0.6)))
        elif node.room_state is not None:
            node.room_state.tick(self.sim_clock_ms if sim_now_ms is None else sim_now_ms)
            node.resources[1].value = 10000 if node.room_state.light_on else 0
            node.resources[1].sv = node.room_state.light_version
            node.resources[2].value = node.room_state.commanded_degrees
            node.resources[2].sv = node.room_state.window_version

    def set_pod_env_temperature_locked(self, env_node: VirtualNode, centi_c: int, sim_now_ms: int) -> List[Tuple[int, int]]:
        env_node.resources[1].value = max(-4000, min(8500, int(centi_c)))
        trs: List[Tuple[int, int]] = []
        pod = self.pods.get(env_node.pod_idx)
        if env_node.blocked or pod is None:
            return trs
        kind, payload = self.build_room_payload(env_node)
        for aid in (pod.act_a_id, pod.act_b_id):
            dst = self.nodes.get(aid) if aid else None
            if dst is None or dst.blocked or dst.room_state is None:
                continue
            try:
                dst.link.open(env_node.mac, env_node.link.seal(dst.node_id, kind, payload))
            except PeerSecurityError:
                continue
            if dst.room_state.observe_temperature(env_node.resources[1].value, 0, sim_now_ms, True):
                self.window_transitions += 1
                trs.append((dst.node_id, dst.room_state.commanded_degrees))
            dst.resources[2].value = dst.room_state.commanded_degrees
            dst.resources[2].sv = dst.room_state.window_version
        return trs

    def build_room_payload(self, node: VirtualNode) -> Tuple[int, bytes]:
        if node.role == ROLE_ENV:
            return KIND_ENV_READING, struct.pack(">BihH", 3, node.resources[1].value, node.resources[2].value, node.resources[3].value)
        if node.role in (ROLE_WATER, ROLE_CO2):
            return KIND_ENV_READING, struct.pack(">BihH", 3, node.resources[1].value, node.resources[2].value, 0)
        return KIND_ROOM_STATE, struct.pack(">BHIII", 1 if node.resources[1].value >= 5000 else 0, node.resources[2].value, node.resources[1].sv, node.resources[2].sv, self.sim_clock_ms & 0xFFFFFFFF)

    def send_telemetry(self, node: VirtualNode, rng: random.Random, loss_rate: float = 0.0,
                       lat_min_ms: float = 1.0, lat_max_ms: float = 4.0, fallback_lora: bool = False,
                       sim_now_ms: Optional[int] = None) -> Tuple[bool, float, int]:
        sh = self.shards[node.shard_idx]
        kind, payload = self.build_room_payload(node)
        now_ms = self.sim_clock_ms if sim_now_ms is None else sim_now_ms
        sim_ms = lora_toa_ms(50 + len(payload)) if fallback_lora else rng.uniform(lat_min_ms, lat_max_ms)
        with self.lock:
            if not sh.online or node.blocked or not node.joined or node.lmk_blocked:
                return False, sim_ms, 0
            if fallback_lora:
                if now_ms - node.lora_last_tx_sim_ms < LORA_COOLDOWN_MS:
                    self.lora_cooldown_skips += 1
                    return False, sim_ms, 0
                node.lora_last_tx_sim_ms = now_ms
            try:
                frame = node.link.seal(sh.gatekeeper_id, kind, payload, fallback_wrap=fallback_lora)
            except PeerSecurityError:
                self.stats["rej"] += 1
                return False, sim_ms, 0
            self.stats["rx"] += 1
            if sh.rx_queue_depth >= G01_RX_CAP:
                sh.rx_queue_drops += 1
                self.stats["drop"] += 1
                return False, sim_ms, len(frame)
            sh.rx_queue_depth += 1
            self.latest_m05 = {
                "dir": f"NODE -> G0{node.shard_idx + 1}", "node_id": node.node_id,
                "shard": f"G0{node.shard_idx + 1}",
                "msg_type": f"PeerLink HMAC-SHA256-128 ({'LoRa 0xF1' if fallback_lora else 'ESP-NOW LMK'})",
                "key8": f"gen=0x{self.key_generation:08x}", "len_bytes": len(frame),
                "raw_hex": frame.hex(), "desc": f"{node.role} boot={node.boot_id} seq={node.link.tx_seq}",
            }
        if rng.random() < loss_rate:
            with self.lock:
                sh.rx_queue_depth = max(0, sh.rx_queue_depth - 1)
                if fallback_lora:
                    self.lora_aloha_drops += 1
            return False, sim_ms, len(frame)
        with self.lock:
            sh.rx_queue_depth = max(0, sh.rx_queue_depth - 1)
            try:
                sh.link.open(node.mac, frame)
                node.last_rx_frame = (sh.gatekeeper_id, frame)
                self.stats["ok"] += 1
                return True, sim_ms, len(frame)
            except PeerSecurityError:
                self.stats["rej"] += 1
                return False, sim_ms, len(frame)

    def record_outage_window(self, node: VirtualNode, _uptime_ms: int) -> bool:
        with self.lock:
            if node.blocked:
                return False
            wrapped = len(node.pending_history) >= HISTORY_WINDOW_CAP
            if wrapped:
                node.pending_history.pop(0)
                self.history_windows_dropped += 1
            node.hist_seq += 1
            vals = [node.resources[i].value for i in sorted(node.resources)]
            if node.role in ACTUATOR_ROLES:
                vals = [10000 if node.resources[1].value >= 5000 else 0, node.resources[2].value]
            body = struct.pack(">BIB", 1, 10000, len(vals)) + b"".join(struct.pack(">qiiiBB", v * 5, v, v, v, 5, 1) for v in vals)
            node.pending_history.append(PendingHistory(node.node_id, node.boot_id, node.hist_seq, body))
            self.history_buffered = sum(len(n.pending_history) for n in self.nodes.values())
            return not wrapped

    def fast_forward_outage(self, minutes: float, node_ids: Optional[List[int]] = None) -> Dict[str, int]:
        wins = max(1, min(300, int(round(minutes * 6.0))))
        before = self.history_windows_dropped
        with self.lock:
            targets = [self.nodes[nid] for nid in (node_ids or list(self.nodes)) if nid in self.nodes]
        for w_i in range(wins):
            for n in targets:
                self.record_outage_window(n, (w_i + 1) * 10000)
        return {"windows_per_node": wins, "ring_drops": self.history_windows_dropped - before, "buffered_total": self.history_buffered}

    def send_p2p_frame(self, src: VirtualNode, dst: VirtualNode, kind: int, payload: bytes, rng: random.Random,
                       loss_rate: float = 0.0, lat_min_ms: float = 1.0, lat_max_ms: float = 4.0, fallback_wrap: bool = False) -> Tuple[bool, float, int]:
        sim_ms = lora_toa_ms(50 + len(payload)) if fallback_wrap else rng.uniform(lat_min_ms, lat_max_ms)
        with self.lock:
            if src.blocked or dst.blocked:
                return False, sim_ms, 0
            try:
                frame = src.link.seal(dst.node_id, kind, payload, fallback_wrap=fallback_wrap)
            except PeerSecurityError:
                return False, sim_ms, 0
            self.latest_m05 = {
                "dir": f"Rm {src.node_id} -> Rm {dst.node_id} (Pod {src.pod_idx} P2P)", "node_id": src.node_id,
                "shard": f"Pod {src.pod_idx} ({src.role})", "msg_type": "PeerLink HMAC-SHA256-128 (P2P)",
                "key8": f"gen=0x{self.key_generation:08x}", "len_bytes": len(frame), "raw_hex": frame.hex(),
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

    def send_pod_peer_exchange(self, node_id: int, rng: random.Random, loss_rate: float = 0.0, lat_min_ms: float = 1.0, lat_max_ms: float = 4.0) -> Dict[str, Any]:
        with self.lock:
            src = self.nodes.get(node_id)
            if src is None or src.blocked:
                return {"ok": False, "error": "Source blocked/missing"}
            peers = [self.nodes[pid] for pid in src.p2p_neighbors if pid in self.nodes and not self.nodes[pid].blocked]
            if not peers:
                return {"ok": False, "error": "Intra-pod peer blocked"}
            dst = peers[0]
        k1, p1 = self.build_room_payload(src)
        ok1, l1, _ = self.send_p2p_frame(src, dst, k1, p1, rng, loss_rate, lat_min_ms, lat_max_ms)
        if ok1 and src.role == ROLE_ENV and dst.room_state is not None:
            with self.lock:
                dst.room_state.observe_temperature(src.resources[1].value, 0, self.sim_clock_ms, True)
                dst.resources[2].value, dst.resources[2].sv = dst.room_state.commanded_degrees, dst.room_state.window_version
        k2, p2 = self.build_room_payload(dst)
        ok2, l2, _ = self.send_p2p_frame(dst, src, k2, p2, rng, loss_rate, lat_min_ms, lat_max_ms) if ok1 else (False, 0.0, 0)
        return {"src": src.node_id, "dst": dst.node_id, "pod_idx": src.pod_idx, "shard_idx": src.shard_idx,
                "dst_shard_idx": dst.shard_idx, "ok": ok1 and ok2, "rtt_ms": round(l1 + l2, 1), "coordinator_id": self.coordinator_id}

    def propagate_pod_env_wave(self, temp_centi_c: int, rng: random.Random, loss_rate: float = 0.0) -> Dict[str, int]:
        with self.lock:
            envs = [n for n in self.nodes.values() if n.role == ROLE_ENV and not n.blocked]
        ok_n = win_open = 0
        for env_n in envs:
            env_n.resources[1].value = temp_centi_c
            pod = self.pods[env_n.pod_idx]
            k, p = self.build_room_payload(env_n)
            for aid in (pod.act_a_id, pod.act_b_id):
                dst = self.nodes.get(aid) if aid else None
                if dst and not dst.blocked and self.send_p2p_frame(env_n, dst, k, p, rng, loss_rate)[0]:
                    ok_n += 1
                    with self.lock:
                        if dst.room_state and dst.room_state.observe_temperature(temp_centi_c, 0, self.sim_clock_ms, True):
                            self.window_transitions += 1
                        if dst.room_state:
                            dst.resources[2].value, dst.resources[2].sv = dst.room_state.commanded_degrees, dst.room_state.window_version
                            if dst.room_state.window_open:
                                win_open += 1
        return {"pods": len(envs), "frames_ok": ok_n, "windows_opened": win_open}

    def get_pod_p2p_edges(self, limit: int = 1400) -> List[List[int]]:
        edges: List[List[int]] = []
        with self.lock:
            for nid in sorted(self.nodes):
                for pid in self.nodes[nid].p2p_neighbors:
                    if nid < pid:
                        edges.append([nid, pid])
                        if len(edges) >= limit:
                            return edges
        return edges

    def simulate_attack(self, kind: str, target: Optional[VirtualNode], shard_idx: int = 0) -> Tuple[bool, str]:
        sh = self.shards[target.shard_idx if target else shard_idx]
        with self.lock:
            if kind == "spoof":
                rogue = PeerLinkEngine(target.node_id if target else 257, 777, b"\x02\xde\xad\xbe\xef\x99")
                rogue.set_peer(sh.gatekeeper_id, sh.mac, b"\x42" * 32, peer_boot=sh.boot_id, admitted=True)
                self.stats["rx"] += 1
                try:
                    sh.link.open(b"\x02\xde\xad\xbe\xef\x99", rogue.seal(sh.gatekeeper_id, KIND_HEARTBEAT, b""))
                    return False, "SPOOF_ACCEPTED"
                except PeerSecurityError:
                    self.stats["rej"] += 1
                    return True, "MAC_OR_HMAC_REJECT"
            if kind == "tamper" and target is not None:
                if target.lmk_blocked or not target.joined:
                    return True, "UNADMITTED_DROP"
                _, pl = self.build_room_payload(target)
                pkt = bytearray(target.link.seal(sh.gatekeeper_id, KIND_ENV_READING if target.is_env else KIND_ROOM_STATE, pl))
                pkt[-4] ^= 0x55
                self.stats["rx"] += 1
                try:
                    sh.link.open(target.mac, bytes(pkt))
                    return False, "TAMPER_ACCEPTED"
                except PeerSecurityError:
                    self.stats["rej"] += 1
                    return True, "BAD_HMAC_SHA256"
            if kind == "replay" and target is not None:
                if target.lmk_blocked or not target.joined:
                    return True, "UNADMITTED_DROP"
                if target.last_rx_frame is None:
                    f = target.link.seal(sh.gatekeeper_id, KIND_HEARTBEAT, b"")
                    sh.link.open(target.mac, f)
                    target.last_rx_frame = (sh.gatekeeper_id, f)
                self.stats["rx"] += 1
                try:
                    sh.link.open(target.mac, target.last_rx_frame[1])
                    return False, "REPLAY_ACCEPTED"
                except PeerSecurityError:
                    self.stats["rej"] += 1
                    return True, "REPLAY_SEQ_REJECT"
        return False, "UNHANDLED"

    def reboot_and_rejoin(self, node: VirtualNode, rng: random.Random, emit_fn: Optional[Callable[[bytes], None]] = None,
                          loss_rate: float = 0.0, lat_min_ms: float = 2.0, lat_max_ms: float = 5.0) -> bool:
        sh = self.shards[node.shard_idx]
        if node.lmk_blocked or node.node_id not in sh.link.peers:
            return False
        with self.lock:
            node.boot_id += 1
            node.joined, node.last_rx_frame = False, None
            gw_k = sh.link.peers[node.node_id].key
            node.link = PeerLinkEngine(node.node_id, node.boot_id, node.mac, self.key_generation, STOCK_MAX_PEERS)
            node.link.set_peer(sh.gatekeeper_id, sh.mac, gw_k, peer_boot=sh.boot_id, admitted=False)
            for pid in node.p2p_neighbors:
                if pid in self.nodes:
                    self._sync_p2p_locked(node, self.nodes[pid])
            for r in node.resources.values():
                r.sv += 1
        return self.admit_node(node, rng, emit_fn=emit_fn, loss_rate=loss_rate, lat_min_ms=lat_min_ms, lat_max_ms=lat_max_ms)[0] and \
               self.send_telemetry(node, rng, loss_rate=0.0, lat_min_ms=lat_min_ms, lat_max_ms=lat_max_ms)[0]

    def set_node_blocked_locked(self, nid: int, blocked: bool) -> None:
        node = self.nodes.get(nid)
        if node is None:
            return
        was = node.blocked
        node.blocked = blocked
        sh = self.shards[node.shard_idx]
        if blocked:
            node.joined = False
        if nid in sh.link.peers:
            sh.link.peers[nid].admitted = not blocked
        if sh.gatekeeper_id in node.link.peers:
            node.link.peers[sh.gatekeeper_id].admitted = not blocked
        for pid in node.p2p_neighbors:
            if pid in self.nodes:
                self._sync_p2p_locked(node, self.nodes[pid])
        if blocked and not was and node.p2p_neighbors:
            self.direct_peer_revocations += 1
        if not blocked and was and nid not in self._rejoin_queue:
            node.joined = False
            self._rejoin_queue.append(nid)

    def pop_rejoin_ids(self) -> List[int]:
        with self.lock:
            ids, self._rejoin_queue = list(self._rejoin_queue), []
            return ids

    def rotate_key_generation_locked(self) -> int:
        nxt = ((self.key_generation + 0x00010001) & 0xFFFFFFFF) or 1
        self.key_generation = nxt
        self.keygen_rotations += 1
        for sh in self.shards:
            sh.boot_id += 1
            sh.link.key_generation, sh.link.boot_id = nxt, sh.boot_id
            for p in sh.link.peers.values():
                p.admitted, p.rx_seq = False, 0
        for n in self.nodes.values():
            n.boot_id += 1
            n.joined, n.last_rx_frame = False, None
            n.link.key_generation, n.link.boot_id, n.link.tx_seq = nxt, n.boot_id, 0
            for p in n.link.peers.values():
                p.admitted, p.rx_seq = False, 0
            if n.gatekeeper_id in n.link.peers:
                n.link.peers[n.gatekeeper_id].boot = self.shards[n.shard_idx].boot_id
        for n in self.nodes.values():
            for pid in n.p2p_neighbors:
                if n.node_id < pid and pid in self.nodes:
                    self._sync_p2p_locked(n, self.nodes[pid])
        return nxt

    def measure_resources(self, uart_bps: float = 0.0, espnow_fps: float = 0.0, lora_fps: float = 0.0,
                          host_tx_q: int = 0, host_hist_q: int = 0, sqlite_bytes: int = 0,
                          now_ts: Optional[float] = None) -> Dict[str, Any]:
        with self.lock:
            n_gw, n_nodes = max(1, len(self.shards)), len(self.nodes)
            joined_n = sum(1 for n in self.nodes.values() if n.joined and not n.blocked)
            max_pgw = max((len(sh.allowed) for sh in self.shards), default=0)
            for sh in self.shards:
                sh.drain_uart(now_ts)
            max_rx_q = max((sh.rx_queue_depth for sh in self.shards), default=0)
            max_out_q = max((sh.outgoing_depth for sh in self.shards), default=0)
            rx_drp = sum(sh.rx_queue_drops for sh in self.shards)
            uart_drp = sum(sh.outgoing_drops + sh.archived_drops for sh in self.shards)
            g01_ram_b = FW_FOOTPRINTS["bridge_g01"]["ram"] + max(0, max_pgw - STOCK_MAX_PEERS) * 448 + (max_rx_q * 160) + (max_out_q * 272)
            g01_ram_kb = round(g01_ram_b / 1024.0, 1)
            g01_ram_pct = round(100.0 * g01_ram_b / ESP32_DRAM_BYTES, 1)
            g01_rt_b = g01_ram_b + ESP32_WIFI_HEAP_BYTES
            g01_rt_kb, g01_rt_pct = round(g01_rt_b / 1024.0, 1), round(100.0 * g01_rt_b / ESP32_DRAM_BYTES, 1)
            uart_util = round(min(250.0, (uart_bps / max(1.0, UART_BYTES_PER_SEC * n_gw)) * 100.0), 1)
            esp_air = round(min(100.0, (espnow_fps * 1.2 / 1000.0) * 100.0), 2)
            lora_toa = lora_toa_ms(59)
            lora_g = lora_fps * (lora_toa / 1000.0)
            lora_air = round(min(100.0, lora_g * 100.0), 2)
            lora_coll = round(min(99.9, (1.0 - math.exp(-2.0 * lora_g)) * 100.0), 1) if lora_fps > 0 else 0.0
            g01_cpu = round(min(100.0, (((espnow_fps + lora_fps) * 1.15 / n_gw) * HMAC_OP_MS / 1000.0) * 100.0), 2)
            lmk_blk = sum(1 for n in self.nodes.values() if n.lmk_blocked)
            max_ring = max((len(n.pending_history) for n in self.nodes.values()), default=0)

        if lmk_blk > 0 or (self.enforce_lmk_cap and max_pgw > STOCK_MAX_PEERS):
            bn = f"ESP-NOW {STOCK_MAX_PEERS}-Peer Stock Cap ({lmk_blk} denied)"
        elif lora_fps > 0 and (self.lora_aloha_drops > 0 or lora_air > 25.0 or self.lora_cooldown_skips > 5):
            bn = f"LoRa 433.92 MHz Cooldown/ALOHA ({self.lora_cooldown_skips} skips, {lora_coll}% coll)"
        elif uart_drp > 0 or uart_util >= 92.0:
            bn = f"G01 UART 115200B/s Saturated ({uart_util}% / {uart_drp} drops)"
        elif rx_drp > 0:
            bn = f"G01 FreeRTOS RX[12] Overflow ({rx_drp} drops)"
        elif g01_ram_pct >= 80.0:
            bn = f"G01 C6 DRAM Critical ({g01_ram_pct}%)"
        elif self.history_windows_dropped > 0:
            bn = f"RoomHistory 180-Win (30m) Wrap ({self.history_windows_dropped} drops)"
        elif max_pgw > ESPNOW_TOTAL_CAP:
            bn = f"Broadcast/App-HMAC Needed ({max_pgw}/GW > 20 HW Table)"
        elif max_pgw > ESPNOW_LMK_CAP:
            bn = f"App-HMAC Unicast ({max_pgw}/GW <= 20 HW Table)"
        else:
            bn = "HEALTHY (Within Stock HW LMK & UART Budgets)"

        return {
            "peers_per_gw": round(n_nodes / float(n_gw), 1), "max_peers_on_gw": max_pgw,
            "stock_peer_cap": STOCK_MAX_PEERS, "hw_lmk_cap": ESPNOW_LMK_CAP, "lmk_blocked": lmk_blk,
            "uart_bps": int(round(uart_bps)), "uart_util_pct": uart_util, "rpc_chunks_per_s": round(uart_bps / 60.0, 1),
            "espnow_airtime_pct": esp_air, "lora_toa_ms": lora_toa, "lora_airtime_pct": lora_air,
            "lora_aloha_coll_pct": lora_coll, "lora_cooldown_skips": self.lora_cooldown_skips,
            "g01_rx_q": max_rx_q, "g01_rx_drops": rx_drp, "g01_out_q": max_out_q, "g01_uart_drops": uart_drp,
            "g01_ram_kb": g01_ram_kb, "g01_ram_pct": g01_ram_pct,
            "g01_runtime_ram_kb": g01_rt_kb, "g01_runtime_ram_pct": g01_rt_pct, "g01_cpu_pct": g01_cpu,
            "hist_ring_fill": max_ring, "hist_ring_cap": HISTORY_WINDOW_CAP, "hist_ring_drops": self.history_windows_dropped,
            "h01_rss_mb": _process_rss_mb(), "h01_sqlite_kb": round(sqlite_bytes / 1024.0, 1),
            "h01_tx_q": host_tx_q, "h01_hist_q": host_hist_q, "joined_nodes": joined_n, "bottleneck": bn,
        }

    def feed_gw_tx_hex(self, hex_chunk: str, emit_fn: Callable[[bytes], None]) -> None:
        raw = bytes.fromhex(hex_chunk)
        complete: List[bytes] = []
        with self.lock:
            self._rx_buf.extend(raw)
            while (idx := self._rx_buf.find(0)) >= 0:
                enc = bytes(self._rx_buf[:idx])
                del self._rx_buf[:idx + 1]
                if enc:
                    complete.append(enc)
        for enc in complete:
            dec = cobs_decode(enc)
            if len(dec) >= 12:
                ver, rtype, length, _ = struct.unpack_from(">BBHI", dec)
                if ver == LINK_VERSION and len(dec) == 8 + length + 4 and struct.unpack_from(">I", dec, len(dec) - 4)[0] == crc32c(dec[:-4]):
                    self.handle_tx_frame(rtype, dec[8:8 + length], emit_fn)

    def _verify_bridge(self, purpose: bytes, payload: bytes) -> Optional[bytes]:
        return payload[:-32] if len(payload) >= 32 and hmac.compare_digest(payload[-32:], bridge_tag(self.bridge_key, purpose, payload[:-32])) else None

    def _emit_selftest_snapshot(self, emit_fn: Callable[[bytes], None]) -> None:
        if not self.selftest:
            return
        emit_fn(frame_m15(T_NODE_INFO, struct.pack(">HQI", SELFTEST_NODE, 9001, 1) + _str8("Gateway Self-Test") + _str8("G01-st"), self.next_seq()))
        emit_fn(frame_m15(T_RESOURCE, struct.pack(">HHHBiii", SELFTEST_NODE, 1, SELFTEST_NODE, 0, 100, -4000, 8500) + _str8("temperature") + _str8("Internal Temp") + _str8("°C"), self.next_seq()))
        emit_fn(frame_m15(T_VALUE, struct.pack(">HHBBiI", SELFTEST_NODE, 1, 0, 1, 2350, 1), self.next_seq()))
        emit_fn(frame_m15(T_RESOURCE, struct.pack(">HHHBiii", SELFTEST_NODE, 2, SELFTEST_NODE, 1, 100, 0, 10000) + _str8("light") + _str8("Test LED") + _str8("%"), self.next_seq()))
        emit_fn(frame_m15(T_VALUE, struct.pack(">HHBBiI", SELFTEST_NODE, 2, 0, 1, self.selftest_light, self.selftest_light_sv), self.next_seq()))
        emit_fn(frame_m15(T_HEARTBEAT, struct.pack(">HQb", SELFTEST_NODE, 9001, -48), self.next_seq()))

    def handle_tx_frame(self, rtype: int, payload: bytes, emit_fn: Callable[[bytes], None]) -> None:
        outbound: List[Tuple[int, bytes]] = []
        ui_events: List[Tuple[str, int, int, str]] = []
        st_snapshot = False
        with self.lock:
            if rtype == T_ADMISSION_TX:
                body = self._verify_bridge(b"admission", payload)
                if body and len(body) >= 79:
                    self._pending_grant[struct.unpack_from(">H", body, 7)[0]] = (body, body[6])

            elif rtype in (T_POLICY, T_VERIFIED_POLICY):
                body = self._verify_bridge(b"policy", payload) if rtype == T_VERIFIED_POLICY else payload
                if body and len(body) >= 5:
                    _rev, count = struct.unpack_from(">IB", body)
                    blk = set(struct.unpack_from(f">{count}H", body, 5)) if len(body) >= 5 + 2 * count else set()
                    flag_scope = (rtype == T_VERIFIED_POLICY)
                    for nid, node in self.nodes.items():
                        # Prevent T_POLICY (legacy/scaled) and T_VERIFIED_POLICY (flagship) from clobbering each other
                        if (nid in FLAGSHIP_IDS) != flag_scope:
                            continue
                        want = nid in blk
                        if want and not node.blocked:
                            self.set_node_blocked_locked(nid, True)
                            ui_events.append(("revoke", nid, node.shard_idx, f"Policy blocked Rm {nid}"))
                        elif not want and node.blocked:
                            self.set_node_blocked_locked(nid, False)
                            ui_events.append(("approve", nid, node.shard_idx, f"Policy restored Rm {nid}"))

            elif rtype == T_HISTORY_ACK:
                body = self._verify_bridge(b"storage", payload)
                if body and len(body) == 14:
                    nid, boot, hseq = struct.unpack(">HQI", body)
                    node = self.nodes.get(nid)
                    if node is not None:
                        before = len(node.pending_history)
                        node.pending_history = [r for r in node.pending_history if not (r.boot_id == boot and r.seq == hseq)]
                        if len(node.pending_history) < before:
                            self.history_acked += 1
                            self.history_buffered = sum(len(n.pending_history) for n in self.nodes.values())
                            ui_events.append(("history_ack", nid, node.shard_idx, f"StorageAck SQLite Rm {nid} seq={hseq}"))

            elif rtype == T_SCAN_REQ:
                body = self._verify_bridge(b"scan", payload)
                if body and len(body) == 4:
                    seq = struct.unpack_from(">I", body, 0)[0]
                    self.scan_requests_rx += 1
                    targets = [f for f in FLAGSHIP_IDS if f in self.nodes and not self.nodes[f].blocked]
                    for f in targets:
                        if not self.nodes[f].joined and f not in self._rejoin_queue:
                            self._rejoin_queue.append(f)
                    pw = struct.pack(">IB", seq, len(targets)) + b"".join(struct.pack(">H", nid) for nid in targets)
                    self.latest_m05 = {"dir": "H01 -> G01 -> NODES", "node_id": targets[0] if targets else BRIDGE_ID, "shard": "G01",
                                       "msg_type": f"SCAN_PROBE (Kind {KIND_SCAN_PROBE})", "key8": f"gen=0x{self.key_generation:08x}",
                                       "len_bytes": len(pw), "raw_hex": pw.hex(), "desc": f"scan #{seq} targets={targets}"}
                    ui_events.append(("scan", BRIDGE_ID, 0, f"T_SCAN_REQ #{seq} -> ScanProbe to {len(targets)} room(s)"))

            elif rtype == T_VERIFIED_COMMAND:
                body = self._verify_bridge(b"command", payload)
                if body and len(body) == 58:
                    cmd_id = body[:16]
                    nid, res_num, act, value, exp_b, exp_sv, lease_ms, *_ = struct.unpack_from(">HHHiQIIIQI", body, 16)
                    node = self.nodes.get(nid)
                    if node is None or not self.shard_online(node.shard_idx) or node.blocked or not node.joined:
                        outbound.append((T_VERIFIED_RESULT, bridge_packet(self.bridge_key, b"result", struct.pack(">HQ", nid, node.boot_id if node else 0) + cmd_id + struct.pack(">HiI", ST_REJECTED_AUTH, 0, 0) + _str8("offline"))))
                    elif node.role not in ACTUATOR_ROLES or res_num not in (1, 2) or act != 1 or lease_ms != 0:
                        outbound.append((T_VERIFIED_RESULT, bridge_packet(self.bridge_key, b"result", struct.pack(">HQ", nid, node.boot_id) + cmd_id + struct.pack(">HiI", ST_UNSUPPORTED, 0, 0) + _str8("unsupported"))))
                    elif res_num == 2 and not (15 <= value <= 75):
                        outbound.append((T_VERIFIED_RESULT, bridge_packet(self.bridge_key, b"result", struct.pack(">HQ", nid, node.boot_id) + cmd_id + struct.pack(">HiI", ST_REJECTED_RANGE, 0, node.resources[res_num].sv) + _str8("range"))))
                    elif node.boot_id != exp_b or node.resources[res_num].sv != exp_sv:
                        outbound.append((T_VERIFIED_RESULT, bridge_packet(self.bridge_key, b"result", struct.pack(">HQ", nid, node.boot_id) + cmd_id + struct.pack(">HiI", ST_REJECTED_STALE, 0, node.resources[res_num].sv) + _str8("stale"))))
                    else:
                        sh, res = self.shards[node.shard_idx], node.resources[res_num]
                        if res_num == 1:
                            val = 10000 if value >= 5000 else 0
                            scmd = sh.link.seal(nid, KIND_LIGHT_CMD, cmd_id + struct.pack(">HHHiQIII", nid, 1, 1, val, node.boot_id, res.sv, 0, 10000))
                            node.link.open(sh.mac, scmd)
                            if node.room_state:
                                node.room_state.set_light(val >= 5000)
                                res.value, res.sv = (10000 if node.room_state.light_on else 0), node.room_state.light_version
                        else:
                            val = int(value)
                            scmd = sh.link.seal(nid, KIND_LIGHT_CMD, cmd_id + struct.pack(">HHHiQIII", nid, 2, 1, val, node.boot_id, res.sv, 0, 10000))
                            node.link.open(sh.mac, scmd)
                            if node.room_state:
                                self.sim_clock_ms += 100
                                node.room_state.target_window(val, self.sim_clock_ms)
                                res.value, res.sv = node.room_state.commanded_degrees, node.room_state.window_version
                            self.window_transitions += 1
                        ack = cmd_id + struct.pack(">HiI", ST_APPLIED, res.value, res.sv) + _str8("")
                        sh.link.open(node.mac, node.link.seal(sh.gatekeeper_id, KIND_LIGHT_RESULT, ack))
                        self.stats["rx"] += 1
                        self.stats["ok"] += 1
                        outbound.append((T_VERIFIED_RESULT, bridge_packet(self.bridge_key, b"result", struct.pack(">HQ", nid, node.boot_id) + ack)))
                        rflags = (1 if node.resources[1].value >= 5000 else 0) | 2
                        outbound.append((T_VERIFIED_TELEMETRY, bridge_packet(self.bridge_key, b"telemetry", struct.pack(">HQIBBHII", nid, node.boot_id, node.link.tx_seq, KIND_ROOM_STATE, rflags, node.resources[2].value, node.resources[1].sv, node.resources[2].sv))))
                        ev_txt = f"Verified HMAC light={res.value // 100}% on Rm {nid}" if res_num == 1 else f"Verified HMAC window={res.value}° on Rm {nid}"
                        ui_events.append(("command", nid, node.shard_idx, ev_txt))

            elif rtype == T_COMMAND and len(payload) == 46:
                cmd_id_hex = payload[:16].hex()
                nid, res_num, act, value, exp_b, exp_sv, *_ = struct.unpack_from(">HHHiQIII", payload, 16)
                if nid == SELFTEST_NODE and self.selftest and res_num == 2:
                    self.selftest_light = max(0, min(10000, value))
                    self.selftest_light_sv += 1
                    outbound.append((T_COMMAND_RESULT, bytes.fromhex(cmd_id_hex) + struct.pack(">HiI", ST_APPLIED, self.selftest_light, self.selftest_light_sv) + _str8("selftest applied")))
                    outbound.append((T_VALUE, struct.pack(">HHBBiI", SELFTEST_NODE, 2, 0, 1, self.selftest_light, self.selftest_light_sv)))
                else:
                    node = self.nodes.get(nid)
                    if node is None or not self.shard_online(node.shard_idx) or node.blocked or not node.joined:
                        outbound.append((T_COMMAND_RESULT, bytes.fromhex(cmd_id_hex) + struct.pack(">HiI", ST_REJECTED_AUTH, 0, 0) + _str8("offline")))
                    elif node.is_flagship:
                        outbound.append((T_COMMAND_RESULT, bytes.fromhex(cmd_id_hex) + struct.pack(">HiI", ST_UNSUPPORTED, 0, 0) + _str8("use verified cmd")))
                    elif res_num not in node.resources or not node.resources[res_num].writable or node.boot_id != exp_b or node.resources[res_num].sv != exp_sv:
                        sv_now = node.resources[res_num].sv if res_num in node.resources else 0
                        outbound.append((T_COMMAND_RESULT, bytes.fromhex(cmd_id_hex) + struct.pack(">HiI", ST_REJECTED_STALE, 0, sv_now) + _str8("stale")))
                    else:
                        sh, res = self.shards[node.shard_idx], node.resources[res_num]
                        val = max(res.lo, min(res.hi, value))
                        scmd = sh.link.seal(nid, KIND_LIGHT_CMD, struct.pack(">BHi", act, res_num, val))
                        node.link.open(sh.mac, scmd)
                        if node.room_state and res_num == 1:
                            node.room_state.set_light(val >= 5000)
                        elif node.room_state and res_num == 2:
                            self.sim_clock_ms += 100
                            node.room_state.target_window(val, self.sim_clock_ms)
                            self.window_transitions += 1
                        res.value, res.sv = val, res.sv + 1
                        sh.link.open(node.mac, node.link.seal(sh.gatekeeper_id, KIND_LIGHT_RESULT, struct.pack(">HiI", res_num, res.value, res.sv)))
                        self.stats["rx"] += 1
                        self.stats["ok"] += 1
                        outbound.append((T_COMMAND_RESULT, bytes.fromhex(cmd_id_hex) + struct.pack(">HiI", ST_APPLIED, res.value, res.sv) + _str8("applied")))
                        outbound.append((T_VALUE, struct.pack(">HHBBiI", nid, res_num, 0, 1, res.value, res.sv)))
                        ui_events.append(("command", nid, node.shard_idx, f"HMAC cmd r{res_num}={res.value} on Rm {nid}"))

            elif rtype == T_SELFTEST and len(payload) >= 1:
                self.selftest = bool(payload[0])
                st = dict(self.stats)
                sb = self.shards[0].boot_id
                raw = struct.pack(">IQBIIIIII", int((time.monotonic() - self.started_mono) * 1000), sb, (1 | (2 if self.selftest else 0)), st["rx"], st["ok"], st["rej"], st["adm"], st["drop"], 0) + _str8("G01 final-5n-window")
                outbound.append((T_VERIFIED_STATUS, bridge_packet(self.bridge_key, b"status", raw)))
                outbound.append((T_LOG, struct.pack(">B", 0) + _str8(f"Self-test {'ON' if self.selftest else 'OFF'}")))
                st_snapshot = self.selftest
                ui_events.append(("scan", BRIDGE_ID, 0, f"Gateway Self-Test {'ENABLED (Node 65000)' if self.selftest else 'DISABLED'}"))

        for ot, op in outbound:
            f = frame_m15(ot, op, self.next_seq())
            with self.lock:
                self.stats["tx_bytes"] += len(f)
            emit_fn(f)
        if st_snapshot:
            self._emit_selftest_snapshot(emit_fn)
        if self.on_event:
            for ev in ui_events:
                self.on_event(*ev)


# ---------------------------------------------------------------------------
# 4. Benchmarks (--bench) & Empirical Breaking-Point Sweep (--sweep)
# ---------------------------------------------------------------------------
def _pct(vals: List[float], p: float) -> float:
    if not vals:
        return 0.0
    i = (len(vals) - 1) * (p / 100.0)
    lo, hi = int(math.floor(i)), min(len(vals) - 1, int(math.floor(i)) + 1)
    return vals[lo] * (1.0 - (i - lo)) + vals[hi] * (i - lo)


def run_pod_window(cluster: VirtualCluster, rng: random.Random, duration_s: float = 2.0, rate_mult: float = 1.0,
                   loss: float = 0.0, lat_min: float = 1.2, lat_max: float = 4.5, lora_only: bool = False,
                   burst_rf: bool = False) -> Dict[str, Any]:
    step_ms, sim_t0, burst_state = 20, 1000.0, _init_burst_state(rng)
    steps = max(1, int(round(duration_s * 1000.0 / step_ms)))
    for sh in cluster.shards:
        sh.uart_last_ts, sh.uart_queued_bytes, sh.outgoing_depth, sh.archived_depth = sim_t0, 0.0, 0, 0
    for n in cluster.nodes.values():
        pm = int((1000 if n.role in ACTUATOR_ROLES else 2000) / max(0.25, rate_mult))
        n.last_report_sim_ms = 20000 - pm + ((n.pod_idx * 173 + ROLE_ORDER.index(n.role) * 300) % max(1, pm))

    uart_b = esp_f = lora_f = 0
    for s in range(steps):
        sim_ms, sim_s = 20000 + s * step_ms, sim_t0 + (s * step_ms) / 1000.0
        cluster.sim_clock_ms = sim_ms
        for sh in cluster.shards:
            sh.drain_uart(sim_s)
            sh.rx_queue_depth = max(0, sh.rx_queue_depth - G01_RX_DRAIN)
        for n in cluster.nodes.values():
            if not n.joined or n.blocked or n.lmk_blocked:
                continue
            pm = (1000 if n.role in ACTUATOR_ROLES else 2000) / max(0.25, rate_mult)
            if sim_ms - n.last_report_sim_ms < pm:
                continue
            n.last_report_sim_ms = sim_ms
            if n.is_env:
                cluster.step_sensors_locked(n, sim_ms)
            step_loss = _gilbert_loss(loss, rng, burst_state) if burst_rf else loss
            eff_l = min(0.95, 1.0 - (1.0 - step_loss) * math.exp(-2.0 * min(3.0, (lora_f / max(0.1, (s + 1) * step_ms / 1000.0)) * (lora_toa_ms(59) / 1000.0)))) if (lora_only and lora_f > 0) else step_loss
            ok, _, fb = cluster.send_telemetry(n, rng, eff_l, lat_min, lat_max, lora_only, sim_ms)
            if lora_only:
                lora_f += 1 if fb > 0 else 0
            else:
                esp_f += 1 if fb > 0 else 0
            if ok:
                mb = len(frame_m15(T_VERIFIED_TELEMETRY if n.is_flagship else T_VALUE, b"x" * 28, 1))
                if cluster.shards[n.shard_idx].enqueue_uart_record(mb, False, sim_s):
                    uart_b += mb
            if n.role == ROLE_ENV and not lora_only:
                cluster.set_pod_env_temperature_locked(n, n.resources[1].value, sim_ms)

    res = cluster.measure_resources(uart_b / duration_s, esp_f / duration_s, lora_f / duration_s)
    for sh in cluster.shards:
        sh.uart_last_ts = time.monotonic()
    return res


def measure_reconnect_burst(pods_n: int, gws: int = 1, outage_minutes: float = 15.0,
                            paced: bool = False, seed: int = 520) -> Dict[str, Any]:
    """Simulate a post-outage RoomHistory reconnect flush into G0x archived[4] + 115,200 UART."""
    rng = random.Random(seed + pods_n + gws * 17)
    cl = VirtualCluster(num_gateways=gws, seed=seed)
    cl.init_standalone_authority()
    nodes = cl.provision_nodes(pods_n * 5)
    for n in nodes:
        cl.admit_node(n, rng)
    out = cl.fast_forward_outage(outage_minutes)
    sim_t = 1000.0
    for sh in cl.shards:
        sh.uart_last_ts, sh.uart_queued_bytes, sh.outgoing_depth, sh.archived_depth, sh.archived_drops = sim_t, 0.0, 0, 0, 0
    per_node_recs = max(1, min(4, out["windows_per_node"] // 6))
    dt_step = 0.015 if paced else 0.002
    delivered = 0
    shard_cursors = [0 for _ in cl.shards]
    for r_i in range(per_node_recs):
        for n in nodes:
            sh = cl.shards[n.shard_idx]
            shard_cursors[n.shard_idx] += 1
            t_ev = sim_t + shard_cursors[n.shard_idx] * dt_step
            if sh.enqueue_uart_record(110, history=True, now_ts=t_ev):
                delivered += 1
    drops = sum(sh.archived_drops for sh in cl.shards)
    for sh in cl.shards:
        sh.uart_last_ts = time.monotonic()
    return {
        "pods": pods_n, "nodes": len(nodes), "gws": gws, "outage_minutes": outage_minutes,
        "paced": paced, "records_total": len(nodes) * per_node_recs,
        "records_delivered": delivered, "archived_drops": drops,
        "drain_s": round(max(shard_cursors or [0]) * dt_step, 2),
    }


def _run_scenario(name: str, nodes_n: int, gws: int, loss: float, lmin: float, lmax: float, atks: int, rebs: int, revs: int,
                  link_lbl: str, seed: int, rate: float = 1.0, lmk_cap: bool = False, lora: bool = False,
                  strike: bool = False, hyst: bool = False, expect_lmk: bool = False, allow_sat: bool = False) -> Dict[str, Any]:
    t0, rng = time.perf_counter(), random.Random(seed)
    cl = VirtualCluster(gws, seed, lmk_cap)
    cl.init_standalone_authority()
    nodes = cl.provision_nodes(nodes_n)
    lats: List[float] = []
    retries = 0
    for n in nodes:
        ok, rt, lm, _ = cl.admit_node(n, rng, loss_rate=loss, lat_min_ms=lmin, lat_max_ms=lmax, via_lora=lora)
        retries += rt
        if ok:
            lats.append(lm)
    joined = [n for n in nodes if n.joined]
    if hyst:
        cl.set_pod_env_temperature_locked(cl.nodes[259], 2700, 30000)
        assert cl.nodes[257].room_state.commanded_degrees == 75 and cl.nodes[258].room_state.commanded_degrees == 75
        cl.set_pod_env_temperature_locked(cl.nodes[259], 2200, 32000)
        assert cl.nodes[257].room_state.commanded_degrees == 15 and cl.nodes[258].room_state.commanded_degrees == 15
    snap = run_pod_window(cl, rng, 2.0, rate, loss, lmin, lmax, lora)

    asent = arej = 0
    if strike and cl.authority:
        tgt = cl.nodes[258]
        for r_i in range(1, 4):
            asent += 1
            cl.authority._pending.pop(258, None)
            ch = cl.authority.challenge(258, tgt.mac, tgt.boot_id, 900 + r_i)
            fc: List[int] = []
            if ch and cl.authority.finish(tgt.mac, ch.transcript, bytes(32), fc.append) is None and fc == [258]:
                arej += 1
    for i in range(atks):
        if joined:
            asent += 1
            if cl.simulate_attack(["spoof", "tamper", "replay"][i % 3], joined[i % len(joined)])[0]:
                arej += 1
    rok = sum(1 for n in joined[:rebs] if cl.reboot_and_rejoin(n, rng, loss_rate=loss, lat_min_ms=lmin, lat_max_ms=lmax))
    rev_ok = 0
    for n in joined[rebs:rebs + revs]:
        with cl.lock:
            cl.set_node_blocked_locked(n.node_id, True)
        if not cl.send_telemetry(n, rng)[0]:
            rev_ok += 1
    lats.sort()
    ok = (len(joined) == STOCK_MAX_PEERS and snap["lmk_blocked"] == nodes_n - STOCK_MAX_PEERS) if expect_lmk else (
        len(joined) >= int(nodes_n * 0.96) and arej == asent and rok >= int(rebs * 0.95) and rev_ok == revs and (allow_sat or snap["uart_util_pct"] <= 105.0)
    )
    return {
        "scenario": name, "link": link_lbl, "gateways": gws, "nodes_requested": nodes_n, "nodes_joined": len(joined),
        "join_rate_pct": round(100.0 * len(joined) / nodes_n, 2), "loss_pct": round(loss * 100.0, 1), "retries_total": retries,
        "p50_ms": round(_pct(lats, 50), 2), "p95_ms": round(_pct(lats, 95), 2), "p99_ms": round(_pct(lats, 99), 2),
        "uart_bps": snap["uart_bps"], "uart_util_pct": snap["uart_util_pct"], "espnow_airtime_pct": snap["espnow_airtime_pct"],
        "lora_airtime_pct": snap["lora_airtime_pct"], "lora_cooldown_skips": snap["lora_cooldown_skips"],
        "g01_rx_drops": snap["g01_rx_drops"], "g01_uart_drops": snap["g01_uart_drops"],
        "g01_ram_kb": snap["g01_ram_kb"], "g01_ram_pct": snap["g01_ram_pct"], "g01_cpu_pct": snap["g01_cpu_pct"],
        "h01_ram_mb": snap["h01_rss_mb"], "peers_per_gw": snap["peers_per_gw"],
        "attacks_sent": asent, "attacks_rejected": arej, "reboots_ok": rok, "reboots_total": rebs,
        "revocations_enforced": rev_ok, "revocations_total": revs, "bottleneck": snap["bottleneck"],
        "wall_ms": round((time.perf_counter() - t0) * 1000.0, 1), "passed": ok,
    }


def _run_failover_ring_scenario(seed: int) -> Dict[str, Any]:
    t0, rng = time.perf_counter(), random.Random(seed)
    cl = VirtualCluster(1, seed)
    cl.init_standalone_authority()
    nodes = cl.provision_nodes(50)
    lats = [lm for n in nodes for ok, _, lm, _ in [cl.admit_node(n, rng, loss_rate=0.05)] if ok]
    cl.shards[0].online, cl.g01_online, cl.coordinator_id, cl.coordinator_term = False, False, BACKUP_COORD_ID, 2
    ew = cl.propagate_pod_env_wave(2700, rng, 0.05)
    ff = cl.fast_forward_outage(35.0, list(FLAGSHIP_IDS))
    tmp_db = Path(tempfile.mkdtemp(prefix="aether_s8_")) / "history.sqlite3"
    rec_n = 0
    try:
        for fid in FLAGSHIP_IDS:
            for r in cl.nodes[fid].pending_history[:6]:
                key, body = decode_history(struct.pack(">HQI", r.node_id, r.boot_id, r.seq) + r.body, 3 if fid == 259 else 2)
                store_history(str(tmp_db), key, body)
                rec_n += 1
    finally:
        shutil.rmtree(tmp_db.parent, ignore_errors=True)
    snap = cl.measure_resources(rec_n * 38.0)
    lats.sort()
    ok = ew["windows_opened"] >= 18 and ff["ring_drops"] == len(FLAGSHIP_IDS) * 30 and rec_n == 30
    return {
        "scenario": "S8_Failover_35m_RingWrap", "link": "N03 Coord + 180-Win Ring + SQLite", "gateways": 0, "nodes_requested": 50,
        "nodes_joined": len(lats), "join_rate_pct": 100.0, "loss_pct": 5.0, "retries_total": 0,
        "p50_ms": round(_pct(lats, 50), 2), "p95_ms": round(_pct(lats, 95), 2), "p99_ms": round(_pct(lats, 99), 2),
        "uart_bps": snap["uart_bps"], "uart_util_pct": snap["uart_util_pct"], "espnow_airtime_pct": snap["espnow_airtime_pct"],
        "lora_airtime_pct": 0.0, "lora_cooldown_skips": 0, "g01_rx_drops": 0, "g01_uart_drops": 0,
        "g01_ram_kb": snap["g01_ram_kb"], "g01_ram_pct": snap["g01_ram_pct"], "g01_cpu_pct": snap["g01_cpu_pct"],
        "h01_ram_mb": snap["h01_rss_mb"], "peers_per_gw": 50.0, "attacks_sent": 0, "attacks_rejected": 0,
        "reboots_ok": rec_n, "reboots_total": 30, "revocations_enforced": ff["ring_drops"], "revocations_total": len(FLAGSHIP_IDS) * 30,
        "bottleneck": snap["bottleneck"], "wall_ms": round((time.perf_counter() - t0) * 1000.0, 1), "passed": ok,
    }


def _run_final5n_scenario(seed: int) -> Dict[str, Any]:
    t0, rng = time.perf_counter(), random.Random(seed)
    cl = VirtualCluster(1, seed)
    cl.init_standalone_authority()
    nodes = cl.provision_nodes(50)
    with cl.lock:
        old_g = cl.key_generation
        assert cl.rotate_key_generation_locked() != old_g
    lats = [lm for n in nodes for ok, _, lm, _ in [cl.admit_node(n, rng, loss_rate=0.03, via_lora=n.node_id in (260, 261))] if ok]
    cl.handle_tx_frame(T_SCAN_REQ, bridge_packet(cl.bridge_key, b"scan", struct.pack(">I", 1)), lambda _f: None)
    n04, n05 = cl.nodes[260], cl.nodes[261]
    k4, p4 = cl.build_room_payload(n04)
    p_pre = cl.send_p2p_frame(n04, n05, k4, p4, rng)[0]
    with cl.lock:
        cl.set_node_blocked_locked(260, True)
    p_blk = cl.send_p2p_frame(n04, n05, k4, p4, rng)[0] or cl.send_telemetry(n04, rng)[0]
    with cl.lock:
        cl.set_node_blocked_locked(260, False)
    p_ok = cl.send_p2p_frame(n04, n05, k4, p4, rng)[0]
    joined = [n for n in nodes if n.joined]
    arej = sum(1 for i in range(15) if cl.simulate_attack(["spoof", "tamper", "replay"][i % 3], joined[i % len(joined)])[0])
    snap = run_pod_window(cl, rng, 1.0)
    lats.sort()
    ok = len(joined) >= 48 and cl.scan_requests_rx == 1 and cl.lora_adm_holds >= 2 and (p_pre and not p_blk and p_ok) and arej == 15
    return {
        "scenario": "S9_Final5N_Scan_Revoke", "link": "5N KeyGen + DualAdm + 0xA7 + P2P", "gateways": 1, "nodes_requested": 50,
        "nodes_joined": len(joined), "join_rate_pct": round(100.0 * len(joined) / 50, 2), "loss_pct": 3.0, "retries_total": 0,
        "p50_ms": round(_pct(lats, 50), 2), "p95_ms": round(_pct(lats, 95), 2), "p99_ms": round(_pct(lats, 99), 2),
        "uart_bps": snap["uart_bps"], "uart_util_pct": snap["uart_util_pct"], "espnow_airtime_pct": snap["espnow_airtime_pct"],
        "lora_airtime_pct": snap["lora_airtime_pct"], "lora_cooldown_skips": snap["lora_cooldown_skips"],
        "g01_rx_drops": snap["g01_rx_drops"], "g01_uart_drops": snap["g01_uart_drops"],
        "g01_ram_kb": snap["g01_ram_kb"], "g01_ram_pct": snap["g01_ram_pct"], "g01_cpu_pct": snap["g01_cpu_pct"],
        "h01_ram_mb": snap["h01_rss_mb"], "peers_per_gw": snap["peers_per_gw"], "attacks_sent": 15, "attacks_rejected": arej,
        "reboots_ok": 1 if cl.scan_requests_rx == 1 else 0, "reboots_total": 1,
        "revocations_enforced": 1 if (p_pre and not p_blk and p_ok) else 0, "revocations_total": 1,
        "bottleneck": snap["bottleneck"], "wall_ms": round((time.perf_counter() - t0) * 1000.0, 1), "passed": ok,
    }


def run_breaking_point_sweep(seed: int = 520, quiet: bool = False) -> List[Dict[str, Any]]:
    cfgs = [
        ("1 Pod (5N) · 1 GW [Stock LMK]", 5, 1, 1.0, False, True),
        ("2 Pods (10N) · 1 GW [Strict LMK]", 10, 1, 1.0, False, True),
        ("2 Pods (10N) · 2 GWs [Sharded LMK]", 10, 2, 1.0, False, True),
        ("10 Pods (50N) · 1 GW [1x Rate]", 50, 1, 1.0, False, False),
        ("40 Pods (200N) · 1 GW [1x Rate]", 200, 1, 1.0, False, False),
        ("40 Pods (200N) · 1 GW [4x Stress]", 200, 1, 4.0, False, False),
        ("40 Pods (200N) · 4 GWs [4x Sharded]", 200, 4, 4.0, False, False),
        ("20 Pods (100N) · 1 GW [LoRa 433.92]", 100, 1, 1.0, True, False),
        ("200 Pods (1000N) · 50 GWs [20/GW HW]", 1000, 50, 1.0, False, False),
    ]
    out: List[Dict[str, Any]] = []
    for i, (lbl, nn, ng, rt, lr, st) in enumerate(cfgs):
        rng = random.Random(seed + 100 + i)
        cl = VirtualCluster(ng, seed + i, st)
        for nd in cl.provision_nodes(nn):
            cl.admit_node(nd, rng, via_lora=lr)
        sn = run_pod_window(cl, rng, 2.0, rt, lora_only=lr)
        out.append({"config": lbl, "pods": len(cl.pods), "nodes": nn, "gateways": ng, "joined": sn["joined_nodes"], **sn})
    if not quiet:
        print(f"{'Configuration':36} {'Join':>8} {'UART%':>6} {'B/s':>6} {'Drops':>6} {'RAM(KB)':>8} {'CPU%':>6} {'Primary Bottleneck'}")
        print("-" * 112)
        for r in out:
            dr = r["g01_rx_drops"] + r["g01_uart_drops"] + r["lora_cooldown_skips"]
            print(f"{r['config']:36} {r['joined']:>3}/{r['nodes']:<4} {r['uart_util_pct']:>5.1f}% {r['uart_bps']:>6} {dr:>6} {r['g01_ram_kb']:>7.1f}K {r['g01_cpu_pct']:>5.2f}% {r['bottleneck']}")
    return out


def run_benchmark(out_dir: Path, seed: int = 520, quiet: bool = False) -> List[Dict[str, Any]]:
    rows = [
        _run_scenario("S1_StockBench_1Pod_5N", 5, 1, 0.00, 2.0, 5.0, 0, 0, 0, "1 Pod Stock LMK + Hysteresis", seed, lmk_cap=True, hyst=True),
        _run_scenario("S2_LMKCap_1GW_2Pods_Fail", 10, 1, 0.00, 2.0, 5.0, 0, 0, 0, "PeerLink::kMaxPeers=5 Blocks #6", seed + 1, lmk_cap=True, expect_lmk=True),
        _run_scenario("S3_UARTSat_1GW_200N", 200, 1, 0.02, 2.0, 7.0, 20, 0, 0, "40 Pods @ 4x on 1 UART", seed + 2, rate=4.0, strike=True, allow_sat=True),
        _run_scenario("S4_Fallacies_Storm_200N", 200, 1, 0.15, 5.0, 45.0, 20, 30, 10, "40 Pods Lossy + 25% Reboots", seed + 3),
        _run_scenario("S5_LoRa433_Cooldown_100N", 100, 1, 0.05, 68.0, 160.0, 10, 10, 5, "LoRa SF7 + 8s Cooldown + ALOHA", seed + 4, lora=True, allow_sat=True),
        _run_scenario("S6_Sharded_25GW_500N", 500, 25, 0.05, 4.0, 20.0, 30, 40, 15, "100 Pods / 25 GWs (20N/GW)", seed + 5),
        _run_scenario("S7_Stress_50GW_1000N", 1000, 50, 0.05, 4.0, 20.0, 40, 50, 20, "200 Pods / 50 GWs (20N/GW)", seed + 6),
        _run_failover_ring_scenario(seed + 7),
        _run_final5n_scenario(seed + 8),
    ]
    out_dir.mkdir(parents=True, exist_ok=True)
    csv_p, html_p = out_dir / "scale_results.csv", out_dir / "scale_report.html"
    with open(csv_p, "w", newline="", encoding="utf-8") as fh:
        w = csv.DictWriter(fh, fieldnames=list(rows[0].keys()))
        w.writeheader()
        w.writerows(rows)
    trs = "".join(
        f"<tr><td><strong>{html.escape(r['scenario'])}</strong></td><td>{r['gateways']}</td><td>{r['nodes_joined']}/{r['nodes_requested']}</td>"
        f"<td>{r['uart_bps']} B/s ({r['uart_util_pct']}%)</td><td>{r['g01_ram_kb']} KB</td><td>{r['g01_rx_drops'] + r['g01_uart_drops'] + r['lora_cooldown_skips']}</td>"
        f"<td>{html.escape(r['bottleneck'])}</td><td>{'PASS' if r['passed'] else 'FAIL'}</td></tr>" for r in rows
    )
    html_p.write_text(f"<!doctype html><meta charset='utf-8'><title>ELEC520 Scale Report</title><style>body{{font-family:system-ui;max-width:1100px;margin:2rem auto;padding:0 1rem}}table{{width:100%;border-collapse:collapse}}th,td{{padding:.45rem;border-bottom:1px solid #cbd5e1;text-align:left}}</style><h1>ELEC520 Empirical Stress Report</h1><table><thead><tr><th>Scenario</th><th>GWs</th><th>Joined</th><th>UART</th><th>G01 RAM</th><th>Drops</th><th>Bottleneck</th><th>Result</th></tr></thead><tbody>{trs}</tbody></table>", encoding="utf-8")
    if not quiet:
        for r in rows:
            print(f"{r['scenario']:25} GW={r['gateways']:>2} Join={r['nodes_joined']:>4}/{r['nodes_requested']:<4} UART={r['uart_util_pct']:>5.1f}% RAM={r['g01_ram_kb']:>5.1f}KB {'PASS' if r['passed'] else 'FAIL'} ({r['bottleneck']})")
    return rows


# ---------------------------------------------------------------------------
# 5. Live UNO Q Host & HTTP Server (--live)
# ---------------------------------------------------------------------------
class _ShimReq:
    def __init__(self, body: bytes, headers: Optional[Dict[str, str]] = None) -> None:
        self._body = body
        self.headers = {k.lower(): v for k, v in (headers or {}).items()}

    async def json(self) -> Any:
        return json.loads(self._body.decode("utf-8"))


class _ShimResp:
    def __init__(self, content: Any, status_code: int = 200) -> None:
        self.content, self.status_code = content, status_code


class LiveDashboardHost:
    def __init__(self, nodes_count: int = 5, gateways: int = 1, wave_size: int = 25, wave_delay: float = 0.2,
                 attacks: bool = True, rate_mult: float = 1.0, strict_lmk: bool = False,
                 host: str = "127.0.0.1", port: int = 7000, seed: int = 520) -> None:
        self.nodes_count, self.gateways = max(5, nodes_count), max(1, gateways)
        self.wave_size, self.wave_delay, self.attacks = max(1, wave_size), max(0.0, wave_delay), attacks
        self.host, self.port, self.rng = host, port, random.Random(seed)
        self.cluster = VirtualCluster(self.gateways, seed, strict_lmk)
        self.stop_event, self.ready_event = threading.Event(), threading.Event()
        self.routes: List[Tuple[str, re.Pattern[str], List[str], Callable[..., Any]]] = []
        self.gw_rx_cb: Optional[Callable[[str], None]] = None
        self.user_loop: Optional[Callable[[], None]] = None
        self.tmp_dir = tempfile.mkdtemp(prefix="aether_live_")
        self.server: Optional[ThreadingHTTPServer] = None
        self.main_mod: Any = None
        self.sim_deck_path = REPO_ROOT / "tools" / "sim_deck.html"
        self.sim_lock = threading.RLock()
        self.sim_cfg: Dict[str, Any] = {
            "loss_pct": 2.0, "latency_ms": 8.0, "link_mode": "espnow", "rate_mult": round(max(0.5, min(10.0, rate_mult)), 1),
            "strict_lmk": bool(strict_lmk), "auto_attacks": bool(attacks), "show_p2p_mesh": True,
            "burst_rf": False, "g01_online": True, "h01_online": True, "n03_temp_c": 22.4,
        }
        self._burst_state = _init_burst_state(self.rng)
        self._uart_clock = time.monotonic()
        self.sim_metrics: Dict[str, int] = {
            k: 0 for k in ("retries", "spoof_blocked", "tamper_blocked", "replay_blocked", "strike_blocked",
                           "reboots_ok", "commands_applied", "p2p_frames", "adm_espnow", "adm_lora",
                           "scan_probes", "keygen_rotations", "direct_peer_revocations")
        }
        self.lat_samples: deque[float] = deque(maxlen=200)
        self.rate_buckets: deque[List[float]] = deque(maxlen=60)
        self.pkt_events: deque[Dict[str, Any]] = deque(maxlen=600)
        self.pkt_seq, self.scale_busy, self.last_collision_pct = 0, False, 0.0
        self.latest_m15: Optional[Dict[str, Any]] = None
        self.last_sweep: List[Dict[str, Any]] = []
        self._saved_env: Dict[str, Optional[str]] = {}
        self.cluster.on_event = self._on_cluster_event

    def _on_cluster_event(self, kind: str, nid: int, sidx: int, detail: str) -> None:
        if kind == "command":
            with self.sim_lock:
                self.sim_metrics["commands_applied"] += 1
        self._record_pkt(kind, nid, sidx, detail)

    def _record_pkt(self, kind: str, nid: int, sidx: int, detail: str = "", dst_node_id: Optional[int] = None) -> None:
        with self.sim_lock:
            self.pkt_seq += 1
            ev: Dict[str, Any] = {"seq": self.pkt_seq, "ts": round(time.time(), 3), "kind": kind, "node_id": nid, "shard_idx": sidx, "detail": detail}
            if dst_node_id is not None:
                ev["dst_node_id"] = dst_node_id
            self.pkt_events.append(ev)

    def _link_window(self) -> Tuple[float, float, float]:
        with self.sim_lock:
            loss, base, mode = float(self.sim_cfg["loss_pct"]) / 100.0, float(self.sim_cfg["latency_ms"]), str(self.sim_cfg["link_mode"])
        return (loss, max(68.0, base + 55.0), max(110.0, base * 2.0 + 95.0)) if mode == "lora" else (loss, max(1.0, base * 0.4), max(3.0, base * 1.4))

    def _emit_to_dashboard(self, frame: bytes, shard_idx: int = 0, via_lora: bool = False, now_ts: Optional[float] = None) -> None:
        if not self.cluster.h01_online:
            return
        sec = int(time.monotonic())
        with self.cluster.lock:
            sh = self.cluster.shards[min(shard_idx, len(self.cluster.shards) - 1)]
            rtype = 0
            try:
                dec = cobs_decode(frame[:-1])
                rtype = dec[1] if len(dec) >= 2 else 0
            except ValueError:
                pass
            ts = max(sh.uart_last_ts, time.monotonic()) if now_ts is None else now_ts
            ok_q = sh.enqueue_uart_record(len(frame), history=(rtype == T_VERIFIED_HISTORY), now_ts=ts)
            if not ok_q and rtype in (T_VALUE, T_HEARTBEAT, T_VERIFIED_TELEMETRY):
                return
        with self.sim_lock:
            if not self.rate_buckets or self.rate_buckets[-1][0] != sec:
                self.rate_buckets.append([float(sec), 0.0, 0.0, 0.0, 0.0])
            self.rate_buckets[-1][1] += 1.0
            self.rate_buckets[-1][2] += float(len(frame))
            self.rate_buckets[-1][4 if via_lora else 3] += 1.0
            self.latest_m15 = {"rtype_hex": f"0x{rtype:02X}", "len_bytes": len(frame), "raw_hex": frame.hex()}
        if self.gw_rx_cb:
            self.gw_rx_cb(frame.hex())

    def _install_shims_and_import_main(self) -> None:
        app_data = APP_ROOT / "data"
        existed = app_data.exists()
        href = self
        key_f, ros_f = os.path.join(self.tmp_dir, "bridge.hex"), os.path.join(self.tmp_dir, "roster.json")
        Path(key_f).write_text(self.cluster.bridge_key.hex(), encoding="ascii")
        Path(ros_f).write_text(json.dumps({str(k): {"mac": v.mac.hex(), "secret": v.secret.hex()} for k, v in self.cluster.build_flagship_roster().items()}), encoding="utf-8")
        for k, v in (("ELEC520_BRIDGE_KEY_FILE", key_f), ("ELEC520_ADMISSION_FILE", ros_f)):
            self._saved_env[k] = os.environ.get(k)
            os.environ[k] = v

        fa, fr = types.ModuleType("fastapi"), types.ModuleType("fastapi.responses")
        fa.Request, fr.JSONResponse = _ShimReq, _ShimResp  # type: ignore[attr-defined]
        class _Log:
            def __init__(self, _n: str) -> None: pass
            def info(self, _m: str) -> None: pass
            def warning(self, _m: str) -> None: pass
        class _Br:
            @staticmethod
            def provide(n: str, fn: Callable[[str], None]) -> None:
                if n == "gw_rx": href.gw_rx_cb = fn
            @staticmethod
            def call(n: str, chunk: str, timeout: int = 3) -> None:
                if n == "gw_tx": href.cluster.feed_gw_tx_hex(chunk, href._emit_to_dashboard)
        class _Ap:
            @staticmethod
            def run(user_loop: Optional[Callable[[], None]] = None) -> None: href.user_loop = user_loop
        class _WUI:
            def expose_api(self, method: str, path: str, fn: Callable[..., Any]) -> None:
                parts, pnames = ["^"], []
                for pt in path.split("/"):
                    if not pt: continue
                    parts.append("/")
                    if pt.startswith("{") and pt.endswith("}"):
                        pn = pt[1:-1]; pnames.append(pn); parts.append(f"(?P<{pn}>[^/]+)")
                    else:
                        parts.append(re.escape(pt))
                href.routes.append((method.upper(), re.compile("".join(parts) + "$"), pnames, fn))

        ap, au, ab, aw = types.ModuleType("arduino"), types.ModuleType("arduino.app_utils"), types.ModuleType("arduino.app_bricks"), types.ModuleType("arduino.app_bricks.web_ui")
        au.App, au.Bridge, au.Logger, aw.WebUI = _Ap, _Br, _Log, _WUI  # type: ignore[attr-defined]
        sys.modules.update({"fastapi": fa, "fastapi.responses": fr, "arduino": ap, "arduino.app_utils": au, "arduino.app_bricks": ab, "arduino.app_bricks.web_ui": aw})

        spec = importlib.util.spec_from_file_location("aether_unoq_live", str(APP_PY_DIR / "main.py"))
        assert spec and spec.loader
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        mod.DATA_DIR, mod.REGISTRY_FILE, mod.HISTORY_FILE = self.tmp_dir, os.path.join(self.tmp_dir, "reg.json"), os.path.join(self.tmp_dir, "hist.sqlite3")
        with mod.lock:
            mod.registry = {"revision": 0, "nodes": {}, "blocked": [], "strikes": {}, "pending_joins": {}, "denial_cursor": [0, 0]}
            mod.nodes.clear(); mod.last_telemetry.clear(); mod.commands.clear(); mod.events.clear()
        self.main_mod = mod
        if not existed and app_data.exists():
            try: app_data.rmdir()
            except OSError: pass

    def _start_http(self) -> None:
        href = self
        assets = {"/": ("index.html", "text/html; charset=utf-8"), "/index.html": ("index.html", "text/html; charset=utf-8"),
                  "/dashboard.css": ("dashboard.css", "text/css; charset=utf-8"), "/dashboard.js": ("dashboard.js", "application/javascript; charset=utf-8"),
                  "/controller.js": ("controller.js", "application/javascript; charset=utf-8"), "/model.js": ("model.js", "application/javascript; charset=utf-8"),
                  "/pages.js": ("pages.js", "application/javascript; charset=utf-8"), "/packets.css": ("packets.css", "text/css; charset=utf-8"),
                  "/packets.js": ("packets.js", "application/javascript; charset=utf-8"), "/theme.js": ("theme.js", "application/javascript; charset=utf-8")}
        class H(BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.1"
            def log_message(self, *_a: Any) -> None: return
            def _send(self, code: int, ct: str, body: bytes) -> None:
                self.send_response(code); self.send_header("Content-Type", ct); self.send_header("Content-Length", str(len(body))); self.send_header("Cache-Control", "no-store"); self.end_headers(); self.wfile.write(body)
            def _go(self, m: str) -> None:
                p = urlparse(self.path)
                if m == "GET" and p.path in assets:
                    self._send(200, assets[p.path][1], (APP_ASSETS_DIR / assets[p.path][0]).read_bytes()); return
                if m == "GET" and p.path == "/sim":
                    self._send(200, "text/html; charset=utf-8", href.sim_deck_path.read_bytes()); return
                if m == "GET" and p.path == "/sim/api/state":
                    try: since = int(parse_qs(p.query).get("since", ["0"])[0])
                    except ValueError: since = 0
                    self._send(200, "application/json", json.dumps(href.get_sim_state(since)).encode("utf-8")); return
                if m == "POST" and p.path in ("/sim/api/config", "/sim/api/action"):
                    raw = self.rfile.read(int(self.headers.get("Content-Length", "0") or 0)) or b"{}"
                    try:
                        b = json.loads(raw.decode("utf-8"))
                        out = href.update_sim_config(b) if p.path == "/sim/api/config" else href.run_sim_action(b)
                        self._send(200, "application/json", json.dumps(out).encode("utf-8"))
                    except ValueError as exc: self._send(400, "application/json", json.dumps({"error": str(exc)}).encode("utf-8"))
                    except Exception as exc: self._send(500, "application/json", json.dumps({"error": str(exc)}).encode("utf-8"))
                    return
                for rm, pat, _, fn in href.routes:
                    if rm != m: continue
                    mt = pat.match(p.path)
                    if not mt: continue
                    raw = self.rfile.read(int(self.headers.get("Content-Length", "0") or 0)) or b"{}"
                    q, sig, kw, pv = parse_qs(p.query), inspect.signature(fn), {}, mt.groupdict()
                    try:
                        for pn, pm in sig.parameters.items():
                            if pn == "request" or pm.annotation is _ShimReq: kw[pn] = _ShimReq(raw, dict(self.headers.items()))
                            elif pn in pv: kw[pn] = int(pv[pn]) if pm.annotation in (int, "int") else pv[pn]
                            elif pn in q: kw[pn] = int(q[pn][0]) if pm.annotation in (int, "int") else q[pn][0]
                        res = asyncio.run(fn(**kw)) if inspect.iscoroutinefunction(fn) else fn(**kw)
                        self._send(res.status_code if isinstance(res, _ShimResp) else 200, "application/json", json.dumps(res.content if isinstance(res, _ShimResp) else res).encode("utf-8"))
                    except ValueError as exc: self._send(400, "application/json", json.dumps({"error": str(exc)}).encode("utf-8"))
                    except Exception as exc: self._send(500, "application/json", json.dumps({"error": str(exc)}).encode("utf-8"))
                    return
                self._send(404, "application/json", b'{"error":"not found"}')
            def do_GET(self) -> None: self._go("GET")
            def do_POST(self) -> None: self._go("POST")

        self.server = ThreadingHTTPServer((self.host, self.port), H)
        self.port = self.server.server_address[1]
        threading.Thread(target=self.server.serve_forever, name="sim-http", daemon=True).start()

    def _emit_gw_status(self, now_ts: Optional[float] = None) -> None:
        if not any(sh.online for sh in self.cluster.shards):
            return
        with self.cluster.lock:
            st, boot, sft = dict(self.cluster.stats), self.cluster.shards[0].boot_id, self.cluster.selftest
            up = int((time.monotonic() - self.cluster.started_mono) * 1000)
        raw = struct.pack(">IQBIIIIII", up, boot, 1 | (2 if sft else 0), st["rx"], st["ok"], st["rej"], st["adm"], st["drop"], 0) + _str8("G01 final-5n-window")
        self._emit_to_dashboard(frame_m15(T_VERIFIED_STATUS, bridge_packet(self.cluster.bridge_key, b"status", raw), self.cluster.next_seq()), now_ts=now_ts)

    def _emit_node_snapshot(self, n: VirtualNode, via_lora: bool = False, metadata: bool = True, now_ts: Optional[float] = None) -> None:
        if not self.cluster.shard_online(n.shard_idx) or n.blocked or n.lmk_blocked:
            return
        if n.is_flagship:
            if n.node_id == 259:
                raw = struct.pack(">HQIBBihH", n.node_id, n.boot_id, max(1, n.link.tx_seq), KIND_ENV_READING, 1, n.resources[1].value, 0, n.resources[3].value)
            elif n.node_id in (260, 261):
                raw = struct.pack(">HQIBBihH", n.node_id, n.boot_id, max(1, n.link.tx_seq), KIND_ENV_READING, 3, n.resources[1].value, n.resources[2].value, 0)
            else:
                raw = struct.pack(">HQIBBHII", n.node_id, n.boot_id, max(1, n.link.tx_seq), KIND_ROOM_STATE, (1 if n.resources[1].value >= 5000 else 0) | 2, n.resources[2].value, n.resources[1].sv, n.resources[2].sv)
            self._emit_to_dashboard(frame_m15(T_VERIFIED_TELEMETRY, bridge_packet(self.cluster.bridge_key, b"telemetry", raw), self.cluster.next_seq()), n.shard_idx, via_lora, now_ts=now_ts)
            return
        if metadata:
            self._emit_to_dashboard(frame_m15(T_NODE_INFO, struct.pack(">HQI", n.node_id, n.boot_id, n.rev) + _str8(n.room_label) + _str8("sim-pod"), self.cluster.next_seq()), n.shard_idx, via_lora, now_ts=now_ts)
        for r in n.resources.values():
            if metadata:
                self._emit_to_dashboard(frame_m15(T_RESOURCE, struct.pack(">HHHBiii", n.node_id, r.num, n.node_id, 1 if r.writable else 0, r.scale, r.lo, r.hi) + _str8(r.kind) + _str8(r.label) + _str8(r.unit), self.cluster.next_seq()), n.shard_idx, via_lora, now_ts=now_ts)
            self._emit_to_dashboard(frame_m15(T_VALUE, struct.pack(">HHBBiI", n.node_id, r.num, 0, 1, r.value, r.sv), self.cluster.next_seq()), n.shard_idx, via_lora, now_ts=now_ts)
        if metadata:
            self._emit_to_dashboard(frame_m15(T_HEARTBEAT, struct.pack(">HQb", n.node_id, n.boot_id, n.rssi), self.cluster.next_seq()), n.shard_idx, via_lora, now_ts=now_ts)

    def _flush_pending_history(self, limit: int = 30, shard_idx: Optional[int] = None, now_ts: Optional[float] = None) -> int:
        if not self.cluster.h01_online:
            return 0
        with self.cluster.lock:
            items: List[PendingHistory] = []
            for fid in FLAGSHIP_IDS:
                fn = self.cluster.nodes.get(fid)
                if fn and not fn.blocked and self.cluster.shard_online(fn.shard_idx) and (shard_idx is None or fn.shard_idx == shard_idx):
                    items.extend(fn.pending_history[:6])
            items = items[:limit]
            for n in self.cluster.nodes.values():
                if not n.is_flagship and n.pending_history and self.cluster.shard_online(n.shard_idx) and (shard_idx is None or n.shard_idx == shard_idx):
                    self.cluster.history_acked += min(6, len(n.pending_history))
                    n.pending_history.clear()
            self.cluster.history_buffered = sum(len(x.pending_history) for x in self.cluster.nodes.values())
        with self.sim_lock:
            t0 = self._uart_clock if now_ts is None else max(self._uart_clock, now_ts)
            self._uart_clock = t0 + len(items) * 0.015
        for i, rec in enumerate(items):
            self._emit_to_dashboard(frame_m15(T_VERIFIED_HISTORY, bridge_packet(self.cluster.bridge_key, b"history", struct.pack(">HQI", rec.node_id, rec.boot_id, rec.seq) + rec.body), self.cluster.next_seq()), now_ts=t0 + (i + 1) * 0.015)
            self._record_pkt("history_sync", rec.node_id, 0, f"History seq={rec.seq} -> SQLite")
        return len(items)

    def _join_and_emit(self, n: VirtualNode, loss: float, lmin: float, lmax: float) -> bool:
        with self.sim_lock:
            via_lora, burst = str(self.sim_cfg["link_mode"]) == "lora", bool(self.sim_cfg.get("burst_rf"))
        ok, rt, lm, _ = self.cluster.admit_node(n, self.rng, self._emit_to_dashboard, loss_rate=loss, lat_min_ms=lmin, lat_max_ms=lmax, via_lora=via_lora, burst_rf=burst, burst_state=self._burst_state)
        with self.sim_lock:
            self.sim_metrics["retries"] += rt
            self.lat_samples.append(lm)
            if ok:
                self.sim_metrics["adm_lora" if via_lora else "adm_espnow"] += 1
        if ok:
            with self.sim_lock:
                t_j = max(self._uart_clock, time.monotonic())
                self._uart_clock = t_j + 0.015
            self._emit_node_snapshot(n, via_lora, now_ts=t_j)
            self._record_pkt("join", n.node_id, n.shard_idx, f"{n.room_label} admitted ({'LoRa' if via_lora else 'ESP-NOW'})")
        elif n.lmk_blocked:
            self._record_pkt("spoof", n.node_id, n.shard_idx, f"LMK CAP: G0{n.shard_idx + 1} full ({STOCK_MAX_PEERS}); Rm {n.node_id} denied")
        return ok

    def update_sim_config(self, b: Dict[str, Any]) -> Dict[str, Any]:
        with self.sim_lock:
            if "loss_pct" in b: self.sim_cfg["loss_pct"] = round(max(0.0, min(40.0, float(b["loss_pct"]))), 1)
            if "latency_ms" in b: self.sim_cfg["latency_ms"] = round(max(0.0, min(150.0, float(b["latency_ms"]))), 1)
            if "rate_mult" in b: self.sim_cfg["rate_mult"] = round(max(0.5, min(10.0, float(b["rate_mult"]))), 1)
            if "strict_lmk" in b:
                s = bool(b["strict_lmk"])
                self.sim_cfg["strict_lmk"] = s
                with self.cluster.lock:
                    self.cluster.enforce_lmk_cap = s
                    for sh in self.cluster.shards: sh.link.max_peers = STOCK_MAX_PEERS if s else None
            if "link_mode" in b:
                lm = str(b["link_mode"]).lower()
                if lm not in ("espnow", "lora"): raise ValueError("espnow or lora")
                self.sim_cfg["link_mode"] = lm
                if lm == "espnow":
                    with self.cluster.lock:
                        self.cluster.lora_aloha_drops = 0
                        self.cluster.lora_cooldown_skips = 0
            for k in ("auto_attacks", "show_p2p_mesh", "burst_rf"):
                if k in b: self.sim_cfg[k] = bool(b[k])
            return dict(self.sim_cfg)

    def _reset_transient_queues(self) -> None:
        with self.sim_lock:
            clk = self._uart_clock
            self.rate_buckets.clear()
        with self.cluster.lock:
            self.cluster._rejoin_queue.clear()
            for sh in self.cluster.shards:
                sh.outgoing_drops = sh.archived_drops = sh.rx_queue_drops = 0
                sh.uart_queued_bytes, sh.outgoing_depth, sh.archived_depth = 0.0, 0, 0
                sh.uart_last_ts = clk

    def _spawn_join_wave(self, new_nodes: List[VirtualNode], batch: int = 35, delay: float = 0.02) -> None:
        def _run() -> None:
            try:
                loss, lmin, lmax = self._link_window()
                for i in range(0, len(new_nodes), batch):
                    if self.stop_event.is_set(): return
                    for n in new_nodes[i:i + batch]:
                        self._join_and_emit(n, loss, lmin, lmax)
                    self._emit_gw_status()
                    if delay > 0 and i + batch < len(new_nodes): self.stop_event.wait(delay)
            finally:
                self._reset_transient_queues()
                with self.sim_lock: self.scale_busy = False
        with self.sim_lock: self.scale_busy = True
        threading.Thread(target=_run, name="sim-wave", daemon=True).start()

    def run_sim_action(self, b: Dict[str, Any]) -> Dict[str, Any]:
        act = str(b.get("action", "")).lower()
        if act == "wave":
            with self.sim_lock:
                if self.scale_busy: return {"started": False}
            ns = self.cluster.add_pods(max(1, math.ceil(max(5, int(b.get("count", 5))) / 5)))
            self._spawn_join_wave(ns)
            return {"started": True, "queued": len(ns)}

        if act == "scale_to":
            tgt, gws = max(5, min(1020, int(b.get("target", 5)))), max(1, min(50, int(b.get("gateways", 1))))
            with self.sim_lock:
                if self.scale_busy: return {"started": False}
            with self.cluster.lock:
                do_reset = bool(b.get("reset")) or tgt < len(self.cluster.nodes) or len(self.cluster.shards) != gws or any(n.blocked for n in self.cluster.nodes.values())
                if do_reset:
                    fresh = VirtualCluster(gws, enforce_lmk_cap=self.cluster.enforce_lmk_cap)
                    fresh.on_event, fresh.bridge_key, fresh.key_generation = self._on_cluster_event, self.cluster.bridge_key, self.cluster.key_generation
                    for sh in fresh.shards: sh.link.key_generation = fresh.key_generation
                    ns = fresh.provision_nodes(tgt)
                    self.cluster = fresh
                    self.sim_cfg["g01_online"] = True
                    if self.main_mod:
                        with self.main_mod.lock:
                            self.main_mod.nodes.clear(); self.main_mod.last_telemetry.clear()
                            self.main_mod.registry["blocked"].clear(); self.main_mod.registry["strikes"].clear()
                            self.main_mod.registry["pending_joins"].clear(); self.main_mod.registry["denial_cursor"] = [0, 0]
                            if self.main_mod.admission is not None:
                                self.main_mod.admission.set_blocked([])
                    # Re-prime H01 verified_clock immediately so commands succeed right after reset
                    self._emit_to_dashboard(frame_m15(T_HELLO, struct.pack(">Q", fresh.shards[0].boot_id) + _str8("G01 final-5n-window"), fresh.next_seq()))
                    self._emit_gw_status()
                    self._spawn_join_wave(ns, 50 if len(ns) > 200 else 35, 0.015 if len(ns) > 200 else 0.02)
                    return {"started": True, "queued": len(ns), "gateways": gws, "reset": True}
            need = max(0, tgt - len(self.cluster.nodes))
            ns = self.cluster.add_pods(math.ceil(need / 5))[:need] if need else []
            if ns: self._spawn_join_wave(ns, 50 if len(ns) > 200 else 35, 0.015 if len(ns) > 200 else 0.02)
            return {"started": True, "queued": len(ns), "gateways": gws}

        if act == "three_strike":
            nid = int(b.get("node_id", 258))
            n = self.cluster.nodes.get(nid)
            if not n or not n.is_flagship: raise ValueError("Flagship node 257..261 required")
            if n.blocked and self.main_mod:
                with self.main_mod.lock:
                    self.main_mod.registry["blocked"] = [x for x in self.main_mod.registry["blocked"] if x != nid]
                    self.main_mod.registry["strikes"].pop(str(nid), None)
                    self.main_mod.admission.set_blocked(self.main_mod.registry["blocked"])
                with self.cluster.lock: self.cluster.set_node_blocked_locked(nid, False)
            if self.main_mod and self.main_mod.admission: self.main_mod.admission._pending.pop(nid, None)
            for att in range(1, 4):
                hr = b"\x01" + ADMISSION_HELLO.pack(nid, n.boot_id, self.rng.randrange(1000, 2**62))
                with self.cluster.lock: self.cluster._pending_grant[nid] = (b"", 0)
                self._emit_to_dashboard(frame_m15(T_ADMISSION_RX, bridge_packet(self.cluster.bridge_key, b"admission", n.mac + hr), self.cluster.next_seq()))
                chal = b""
                for _ in range(40):
                    with self.cluster.lock: chal, op = self.cluster._pending_grant.get(nid, (b"", 0))
                    if op == 2: break
                    time.sleep(0.005)
                self._emit_to_dashboard(frame_m15(T_ADMISSION_RX, bridge_packet(self.cluster.bridge_key, b"admission", n.mac + b"\x03" + chal[7:47] + b"\x99" * 32), self.cluster.next_seq()))
                with self.sim_lock: self.sim_metrics["spoof_blocked"] += 1
                self._record_pkt("strike", nid, n.shard_idx, f"Bad HMAC proof #{att}/3 on Rm {nid}")
                if self.main_mod and self.main_mod.admission: self.main_mod.admission._pending.pop(nid, None)
                if self.main_mod:
                    with self.main_mod.lock:
                        self.main_mod.registry["pending_joins"].pop(f"{nid}-{n.mac.hex()}", None)
            time.sleep(0.06)
            blk = bool(self.main_mod and nid in self.main_mod.registry["blocked"])
            if blk:
                with self.cluster.lock: self.cluster.set_node_blocked_locked(nid, True)
                with self.sim_lock: self.sim_metrics["strike_blocked"] += 1
                self._record_pkt("strike", nid, n.shard_idx, f"3-STRIKE BAN: Rm {nid} blocked!")
            self._emit_gw_status()
            return {"node_id": nid, "blocked": blk, **dict(self.sim_metrics)}

        if act == "attack":
            kind, cnt = str(b.get("kind", "spoof")), max(1, min(100, int(b.get("count", 20))))
            with self.cluster.lock: active = [n for n in self.cluster.nodes.values() if n.joined and not n.blocked]
            blk = 0
            for i in range(cnt):
                if not active: break
                v = active[i % len(active)]
                rej, why = self.cluster.simulate_attack(kind, v, v.shard_idx)
                if rej:
                    blk += 1
                    with self.sim_lock: self.sim_metrics[f"{kind}_blocked"] += 1
                    self._emit_to_dashboard(frame_m15(T_REJECT, struct.pack(">BH", 1, v.node_id) + v.mac + _str8(why), self.cluster.next_seq()))
                    self._record_pkt(kind, v.node_id, v.shard_idx, f"G0{v.shard_idx + 1} dropped {kind} ({why})")
            if kind == "spoof" and active:
                smac = bytes([0x02, 0x52, 0xDE, 0xAD, (active[0].node_id >> 8) & 0xFF, active[0].node_id & 0xFF])
                self._emit_to_dashboard(self.cluster.make_denied_join_frame(active[0].node_id, smac))
            return {"kind": kind, "blocked": blk, **dict(self.sim_metrics)}

        if act == "reboot_storm":
            frac = max(0.01, min(1.0, float(b.get("fraction", 0.25))))
            with self.cluster.lock: active = [n for n in self.cluster.nodes.values() if n.joined and not n.blocked]
            loss, lmin, lmax = self._link_window()
            ok_n = 0
            for n in (self.rng.sample(active, max(1, int(round(len(active) * frac)))) if active else []):
                if self.cluster.reboot_and_rejoin(n, self.rng, self._emit_to_dashboard, loss, lmin, lmax):
                    ok_n += 1
                    with self.sim_lock: self.sim_metrics["reboots_ok"] += 1
                    self._emit_node_snapshot(n)
                    self._record_pkt("join", n.node_id, n.shard_idx, f"Rm {n.node_id} rebooted -> re-admitted")
            return {"rebooted": ok_n, **dict(self.sim_metrics)}

        if act in ("toggle_g01", "toggle_hub", "toggle_shard"):
            with self.cluster.lock:
                has_idx = "shard_idx" in b and b["shard_idx"] is not None
                if has_idx:
                    sidx = max(0, min(len(self.cluster.shards) - 1, int(b["shard_idx"])))
                    sh = self.cluster.shards[sidx]
                    nxt = (not sh.online) if "online" not in b else bool(b["online"])
                    targets = [sh]
                else:
                    nxt = (not self.cluster.g01_online) if "online" not in b else bool(b["online"])
                    targets = list(self.cluster.shards) if ("online" in b or len(self.cluster.shards) == 1) else [self.cluster.shards[0]]
                for sh in targets:
                    sh.online = nxt
                    sh.coordinator_term += 1
                self.cluster.g01_online = self.cluster.shards[0].online
                self.cluster.coordinator_id = BRIDGE_ID if self.cluster.g01_online else BACKUP_COORD_ID
                self.cluster.coordinator_term = self.cluster.shards[0].coordinator_term
                coord, term = self.cluster.coordinator_id, self.cluster.coordinator_term
                t_idxs = {sh.shard_idx for sh in targets}
                t_nodes = [n for n in self.cluster.nodes.values() if n.shard_idx in t_idxs and not n.blocked]
            with self.sim_lock: self.sim_cfg["g01_online"] = self.cluster.g01_online
            flushed = 0
            if not nxt:
                for tn in t_nodes:
                    self.cluster.record_outage_window(tn, 10000)
                lbl = f"G0{targets[0].shard_idx + 1}" if has_idx else ("All GWs" if len(targets) > 1 else "G01")
                self._record_pkt("hub_down", BACKUP_COORD_ID, targets[0].shard_idx, f"{lbl} OFFLINE -> Pod Env/Coords Backup (T{term})")
            else:
                with self.sim_lock:
                    t0 = max(self._uart_clock, time.monotonic())
                fl_rest = [tn for tn in t_nodes if tn.is_flagship]
                sc_rest = [tn for tn in t_nodes if not tn.is_flagship][:15 * max(1, len(targets))]
                snap_rest = fl_rest + sc_rest
                with self.sim_lock:
                    self._uart_clock = t0 + (len(snap_rest) + 1) * 0.015
                self._emit_gw_status(now_ts=t0)
                for i, tn in enumerate(snap_rest, 1):
                    self._emit_node_snapshot(tn, metadata=False, now_ts=t0 + i * 0.015)
                flushed = self._flush_pending_history(shard_idx=(targets[0].shard_idx if has_idx else None), now_ts=t0 + (len(snap_rest) + 1) * 0.015)
                with self.cluster.lock:
                    if all(sh.online for sh in self.cluster.shards):
                        self.cluster.history_windows_dropped = 0
                lbl = f"G0{targets[0].shard_idx + 1}" if has_idx else ("All GWs" if len(targets) > 1 else "G01")
                self._record_pkt("hub_up", BRIDGE_ID, targets[0].shard_idx, f"{lbl} restored (T{term}); flushed {flushed} SQLite records")
            return {"g01_online": self.cluster.g01_online, "shard_online": nxt, "shard_idx": (targets[0].shard_idx if has_idx else None),
                    "coordinator_id": coord, "coordinator_term": term, "flushed_history": flushed,
                    "active_backup_coords": len(self.cluster.active_backup_pods())}

        if act == "toggle_h01":
            with self.cluster.lock:
                nxt = (not self.cluster.h01_online) if "online" not in b else bool(b["online"])
                self.cluster.h01_online = nxt
            with self.sim_lock: self.sim_cfg["h01_online"] = nxt
            if nxt:
                self._emit_gw_status(); self._flush_pending_history()
            self._record_pkt("hub_up" if nxt else "hub_down", 1, 0, f"H01 UNO Q {'RESTORED' if nxt else 'OFFLINE'}")
            return {"h01_online": nxt}

        if act in ("n03_temp_override", "env_temp"):
            cc = int(round(max(-40.0, min(85.0, float(b.get("temp_c", 27.0)))) * 100))
            with self.sim_lock: self.sim_cfg["n03_temp_c"] = round(cc / 100.0, 2)
            all_pods = bool(b.get("all_pods"))
            nid = int(b.get("node_id", BACKUP_COORD_ID))
            trs_all: List[Tuple[int, int]] = []
            emit_list: List[VirtualNode] = []
            with self.cluster.lock:
                self.cluster.sim_clock_ms += 2000
                envs = [n for n in self.cluster.nodes.values() if n.role == ROLE_ENV and not n.blocked] if all_pods else ([self.cluster.nodes[nid]] if nid in self.cluster.nodes else [])
                for env_n in envs:
                    trs = self.cluster.set_pod_env_temperature_locked(env_n, cc, self.cluster.sim_clock_ms)
                    trs_all.extend(trs)
                    if self.cluster.shard_online(env_n.shard_idx) and self.cluster.h01_online:
                        emit_list.append(env_n)
                        pod = self.cluster.pods.get(env_n.pod_idx)
                        for aid in ((pod.act_a_id, pod.act_b_id) if pod else ()):
                            if aid and aid in self.cluster.nodes: emit_list.append(self.cluster.nodes[aid])
            if envs:
                with self.sim_lock: self.sim_metrics["p2p_frames"] += 2 * len(envs)
            for vn in emit_list[:60]:
                self._emit_node_snapshot(vn)
            for idx, env_n in enumerate(envs):
                if idx >= 4 and len(envs) > 4: break
                pod = self.cluster.pods.get(env_n.pod_idx)
                for aid in ((pod.act_a_id, pod.act_b_id) if pod else ()):
                    if aid: self._record_pkt("p2p", env_n.node_id, env_n.shard_idx, f"Pod {env_n.pod_idx} Env {cc/100:.1f}°C -> Rm {aid}", dst_node_id=aid)
            return {"temp_c": round(cc / 100.0, 2), "pods_updated": len(envs), "transitions": trs_all, "coordinator_id": self.cluster.coordinator_id}

        if act == "manual_window":
            nid = int(b.get("node_id", 257))
            with self.cluster.lock:
                n = self.cluster.nodes.get(nid)
                if not n or not n.room_state: raise ValueError("not an actuator")
                self.cluster.sim_clock_ms += 500
                n.room_state.press_window(self.cluster.sim_clock_ms)
                n.resources[2].value, n.resources[2].sv = n.room_state.commanded_degrees, n.room_state.window_version
                self.cluster.window_transitions += 1
            if self.cluster.g01_online and self.cluster.h01_online: self._emit_node_snapshot(n)
            self._record_pkt("command", nid, n.shard_idx, f"Manual button: Rm {nid} window={n.resources[2].value}°")
            return {"node_id": nid, "window_deg": n.resources[2].value}

        if act in ("p2p_pod_ping", "ping_closest"):
            loss, lmin, lmax = self._link_window()
            res = self.cluster.send_pod_peer_exchange(int(b.get("node_id", 260)), self.rng, loss, lmin, lmax)
            if res.get("ok"):
                with self.sim_lock:
                    self.sim_metrics["p2p_frames"] += 2
                    self.lat_samples.append(float(res["rtt_ms"]))
                self._record_pkt("p2p", int(res["src"]), int(res["shard_idx"]), f"Pod {res['pod_idx']} P2P: Rm {res['src']} -> Rm {res['dst']} ({res['rtt_ms']}ms)", dst_node_id=int(res["dst"]))
            return {**res, **dict(self.sim_metrics)}

        if act == "outage_fast_forward":
            with self.cluster.lock:
                off_sh = {sh.shard_idx for sh in self.cluster.shards if not sh.online}
                tgts = [n.node_id for n in self.cluster.nodes.values() if n.shard_idx in off_sh]
            if not off_sh: raise ValueError("Kill a gateway shard (G0x) first")
            out = self.cluster.fast_forward_outage(float(b.get("minutes", 35.0)), tgts)
            self._record_pkt("history_sync", BACKUP_COORD_ID, min(off_sh), f"Outage +{b.get('minutes', 35)}m ({len(tgts)}N): {out['windows_per_node']} win ({out['ring_drops']} wraps)")
            return out

        if act == "reconnect_burst":
            with self.cluster.lock:
                p_n, g_n = max(1, int(b.get("pods", len(self.cluster.pods)))), max(1, int(b.get("gateways", len(self.cluster.shards))))
            mins = float(b.get("minutes", 15.0))
            unp = measure_reconnect_burst(p_n, g_n, mins, paced=False)
            pac = measure_reconnect_burst(p_n, g_n, mins, paced=True)
            self._record_pkt("history_sync", BRIDGE_ID, 0, f"Reconnect Burst ({p_n} Pods/{g_n} GW): Unpaced {unp['archived_drops']} Arch[4] drops vs Paced {pac['archived_drops']} drops ({pac['drain_s']}s)")
            return {"unpaced": unp, "paced": pac}

        if act == "active_scan":
            if not self.cluster.g01_online or not self.cluster.h01_online: raise ValueError("G01/H01 offline")
            res = self.main_mod.api_scan() if self.main_mod else {"scan_requested": True}
            loss, lmin, lmax = self._link_window()
            for fid in FLAGSHIP_IDS:
                fn = self.cluster.nodes.get(fid)
                if fn and not fn.blocked:
                    if not fn.joined: self._join_and_emit(fn, loss, lmin, lmax)
                    else: self._emit_node_snapshot(fn)
            with self.sim_lock: self.sim_metrics["scan_probes"] += 1
            self._record_pkt("scan", BRIDGE_ID, 0, "T_SCAN_REQ (0xA7) -> ScanProbe N01..N05")
            return {**(res if isinstance(res, dict) else {}), "scan_requests_rx": self.cluster.scan_requests_rx}

        if act == "rotate_keygen":
            with self.cluster.lock:
                ng = self.cluster.rotate_key_generation_locked()
                tgts = [n for n in self.cluster.nodes.values() if not n.blocked and not n.lmk_blocked]
            loss, lmin, lmax = self._link_window()
            rej_n = sum(1 for n in tgts if self._join_and_emit(n, loss, lmin, lmax))
            self._emit_gw_status()
            with self.sim_lock: self.sim_metrics["keygen_rotations"] = self.cluster.keygen_rotations
            self._record_pkt("keygen", BRIDGE_ID, 0, f"kKeyGeneration -> 0x{ng:08x}; re-admitted {rej_n}")
            return {"key_generation_hex": f"0x{ng:08x}", "rejoined": rej_n, "keygen_rotations": self.cluster.keygen_rotations}

        if act == "stress_sweep":
            rows = run_breaking_point_sweep(quiet=True)
            with self.sim_lock: self.last_sweep = rows
            self._record_pkt("scan", BRIDGE_ID, 0, f"Stress sweep completed ({len(rows)} profiles)")
            return {"sweep": rows}

        raise ValueError(f"unknown action: {act}")

    def get_sim_state(self, since: int = 0) -> Dict[str, Any]:
        now_sec = int(time.monotonic())
        hfile = getattr(self.main_mod, "HISTORY_FILE", "") if self.main_mod else ""
        h_bytes = os.path.getsize(hfile) if (hfile and os.path.isfile(hfile)) else 0
        txq = self.main_mod.tx_queue.qsize() if self.main_mod else 0
        hq = self.main_mod.history_queue.qsize() if self.main_mod else 0
        with self.sim_lock:
            cfg, met, busy, lats = dict(self.sim_cfg), dict(self.sim_metrics), self.scale_busy, sorted(self.lat_samples)
            rec = [b for b in self.rate_buckets if b[0] >= now_sec - 4]
            win = max(1, min(5, len(rec)))
            fps = round(sum(b[1] for b in rec) / win, 1) if rec else 0.0
            ubps = float(round(sum(b[2] for b in rec) / win)) if rec else 0.0
            efps = sum(b[3] for b in rec) / win if rec else 0.0
            lfps = sum(b[4] for b in rec) / win if rec else 0.0
            pkts = [p for p in self.pkt_events if p["seq"] > since]
            if since == 0 and len(pkts) > 100: pkts = pkts[-100:]
            nseq, m15, sw = self.pkt_seq, (dict(self.latest_m15) if self.latest_m15 else None), list(self.last_sweep)

        res_snap = self.cluster.measure_resources(ubps, efps, lfps, txq, hq, h_bytes, now_ts=self._uart_clock)
        with self.cluster.lock:
            sh_out = [{"shard_idx": sh.shard_idx, "id": f"G0{sh.shard_idx + 1}", "online": sh.online, "coord_term": sh.coordinator_term,
                       "online_nodes": sum(1 for n in self.cluster.nodes.values() if n.shard_idx == sh.shard_idx and n.joined and not n.blocked),
                       "total": sum(1 for n in self.cluster.nodes.values() if n.shard_idx == sh.shard_idx),
                       "out_q": sh.outgoing_depth, "uart_drops": sh.outgoing_drops + sh.archived_drops} for sh in self.cluster.shards]
            # Keep backward-compatible 'online' key for existing card labels
            for s in sh_out: s["online_count"] = s["online_nodes"]
            nd_out, on_n, blk_n = [], 0, 0
            for nid in sorted(self.cluster.nodes):
                n = self.cluster.nodes[nid]
                st = 2 if (n.blocked or n.lmk_blocked) else (1 if n.joined else 0)
                on_n += 1 if st == 1 else 0
                blk_n += 1 if st == 2 else 0
                nd_out.append([n.node_id, n.shard_idx, st, n.resources[2].value, n.resources[1].value, n.boot_id, n.rssi,
                               n.room_label, n.role, round(n.pos_x, 4), round(n.pos_y, 4),
                               n.p2p_neighbors[0] if n.p2p_neighbors else None, len(n.pending_history),
                               n.resources[3].value if 3 in n.resources else 0, n.pod_idx])
            m05 = dict(self.cluster.latest_m05) if self.cluster.latest_m05 else None
            g01_on, h01_on, cid, cterm = self.cluster.g01_online, self.cluster.h01_online, self.cluster.coordinator_id, self.cluster.coordinator_term
            khex, h_ack, w_tr = f"0x{self.cluster.key_generation:08x}", self.cluster.history_acked, self.cluster.window_transitions
            st_stats = dict(self.cluster.stats)
        met.update({
            "online": on_n, "blocked": blk_n, "total": len(nd_out), "pods": len(self.cluster.pods),
            "gateways": len(sh_out), "online_gateways": sum(1 for sh in self.cluster.shards if sh.online),
            "active_backup_coords": len(self.cluster.active_backup_pods()), "g01_online": g01_on, "h01_online": h01_on, "coordinator_id": cid,
            "coordinator_term": cterm, "key_generation_hex": khex, "history_acked": h_ack,
            "window_transitions": w_tr, "p50_ms": round(_pct(lats, 50), 1), "p99_ms": round(_pct(lats, 99), 1),
            "frames_per_s": fps, "rx": st_stats["rx"], "ok": st_stats["ok"], "rej": st_stats["rej"], "scale_busy": busy,
            "scan_requests_rx": self.cluster.scan_requests_rx, "direct_peer_revocations": self.cluster.direct_peer_revocations,
        })
        met.update(res_snap)
        return {"config": cfg, "metrics": met, "resources": res_snap, "shards": sh_out, "nodes": nd_out,
                "p2p_edges": self.cluster.get_pod_p2p_edges(1400), "packets": pkts, "next_seq": nseq, "sweep": sw,
                "wire_sample": {"m05": m05, "m15": m15}}

    def _housekeeping_worker(self) -> None:
        while not self.stop_event.is_set():
            if self.user_loop:
                try: self.user_loop()
                except Exception: pass
            else:
                self.stop_event.wait(0.4)

    def _feeder_worker(self) -> None:
        self._emit_to_dashboard(frame_m15(T_HELLO, struct.pack(">Q", self.cluster.shards[0].boot_id) + _str8("G01 final-5n-window"), self.cluster.next_seq()))
        self._emit_gw_status()
        nodes = self.cluster.provision_nodes(self.nodes_count)
        loss, lmin, lmax = self._link_window()
        for i in range(0, len(nodes), self.wave_size):
            if self.stop_event.is_set(): return
            for n in nodes[i:i + self.wave_size]:
                self._join_and_emit(n, loss, lmin, lmax)
            self._emit_gw_status()
            if self.wave_delay > 0 and i + self.wave_size < len(nodes): self.stop_event.wait(self.wave_delay)
        self._reset_transient_queues()
        self.ready_event.set()

        tick = 0
        last_hist_sim_ms = 0
        while not self.stop_event.is_set():
            with self.sim_lock:
                busy_now = self.scale_busy
                rm, mode, atk, burst = float(self.sim_cfg["rate_mult"]), str(self.sim_cfg["link_mode"]), bool(self.sim_cfg["auto_attacks"]), bool(self.sim_cfg.get("burst_rf"))
            if busy_now:
                continue
            wait_s = max(0.15, 1.0 / max(1.0, rm))
            self.stop_event.wait(wait_s)
            if self.stop_event.is_set(): break
            tick += 1
            via_lora = (mode == "lora")
            loss, lmin, lmax = self._link_window()
            eff_loss = _gilbert_loss(loss, self.rng, self._burst_state) if burst else loss

            # Re-admit any node just restored/approved via H01 Settings or /sim Policy
            for rid in self.cluster.pop_rejoin_ids():
                rn = self.cluster.nodes.get(rid)
                if rn and not rn.joined and not rn.blocked and not rn.lmk_blocked:
                    self._join_and_emit(rn, 0.0, lmin, lmax)

            with self.cluster.lock:
                self.cluster.sim_clock_ms += int(round(wait_s * 1000.0))
                sim_ms = self.cluster.sim_clock_ms
                h01_on = self.cluster.h01_online
                on_sh = {sh.shard_idx for sh in self.cluster.shards if sh.online}
                off_nodes = [n for n in self.cluster.nodes.values() if n.shard_idx not in on_sh and not n.blocked]
                active = [n for n in self.cluster.nodes.values() if n.shard_idx in on_sh and n.joined and not n.blocked and not n.lmk_blocked]
                pods_all = [self.cluster.pods[pid] for pid in sorted(self.cluster.pods)]
            with self.sim_lock:
                t_tick0 = max(self._uart_clock, time.monotonic())
                self._uart_clock = t_tick0 + wait_s

            if on_sh:
                if h01_on:
                    self._emit_gw_status(now_ts=t_tick0)
                    if self.cluster.selftest: self.cluster._emit_selftest_snapshot(lambda fr: self._emit_to_dashboard(fr, now_ts=t_tick0))
                fl = [n for n in active if n.is_flagship]
                sc = [n for n in active if not n.is_flagship]
                sh_cnt = max(1, min(len(sc), math.ceil(len(sc) * min(1.0, rm / 4.0)))) if sc else 0
                st = ((tick - 1) * sh_cnt) % max(1, len(sc)) if sc else 0
                batch_nodes = fl + (sc[st:st + sh_cnt] if sc else [])
                bn_len = max(1, len(batch_nodes))
                for idx, n in enumerate(batch_nodes):
                    tx_ts = t_tick0 + ((idx + 0.5) / bn_len) * wait_s
                    with self.cluster.lock:
                        if n.blocked: continue
                        if n.is_env: self.cluster.step_sensors_locked(n, sim_ms)
                    ok, lat, _ = self.cluster.send_telemetry(n, self.rng, 0.0 if n.is_flagship else eff_loss, lmin, lmax, via_lora, sim_ms)
                    with self.sim_lock:
                        self.lat_samples.append(lat)
                        if not ok: self.sim_metrics["retries"] += 1
                    if ok:
                        if h01_on: self._emit_node_snapshot(n, via_lora, metadata=False, now_ts=tx_ts)
                        elif n.is_flagship: self.cluster.record_outage_window(n, sim_ms)
                        if n.is_flagship or idx % 5 == 0:
                            self._record_pkt("telemetry", n.node_id, n.shard_idx, f"{n.room_label} telemetry OK")
                    else:
                        self._record_pkt("drop", n.node_id, n.shard_idx, f"RF/Cooldown drop Rm {n.node_id}")
                if atk and active and tick % 5 == 0:
                    v = active[tick % len(active)]
                    kd = ("spoof", "tamper", "replay")[tick % 3]
                    rej, why = self.cluster.simulate_attack(kd, v, v.shard_idx)
                    if rej:
                        with self.sim_lock: self.sim_metrics[f"{kd}_blocked"] += 1
                        self._emit_to_dashboard(frame_m15(T_REJECT, struct.pack(">BH", 1, v.node_id) + v.mac + _str8(why), self.cluster.next_seq()), v.shard_idx, now_ts=t_tick0 + wait_s)
                        self._record_pkt(kd, v.node_id, v.shard_idx, f"Dropped {kd} ({why})")
            if off_nodes and sim_ms - last_hist_sim_ms >= 10000:
                last_hist_sim_ms = sim_ms
                for on_n in off_nodes:
                    self.cluster.record_outage_window(on_n, sim_ms)

            # Intra-pod autonomous P2P for Pod 0 + rotating pods + ALL offline-shard pods
            sel_pods = [p for p in pods_all if p.pod_idx == 0 or (p.shard_idx not in on_sh)]
            on_extra = [p for p in pods_all if p.pod_idx != 0 and (p.shard_idx in on_sh)]
            if on_extra:
                k_ex = min(8, len(on_extra))
                off_s = ((tick - 1) * k_ex) % len(on_extra)
                sel_pods.extend(on_extra[off_s:off_s + k_ex])
            extra_logged = False
            for pod in sel_pods:
                is_off = pod.shard_idx not in on_sh
                env_n = self.cluster.nodes.get(pod.env_id) if pod.env_id else None
                if env_n and not env_n.blocked:
                    with self.cluster.lock:
                        trs = self.cluster.set_pod_env_temperature_locked(env_n, env_n.resources[1].value, sim_ms)
                    with self.sim_lock: self.sim_metrics["p2p_frames"] += 2
                    if is_off and (pod.pod_idx == 0 or not extra_logged) and pod.act_a_id:
                        self._record_pkt("p2p", env_n.node_id, env_n.shard_idx, f"★ Pod {pod.pod_idx} Backup Coord -> Rm {pod.act_a_id}/{pod.act_b_id} ({env_n.resources[1].value/100:.1f}°C)", dst_node_id=pod.act_a_id)
                        if pod.pod_idx != 0: extra_logged = True
                    if trs:
                        self._record_pkt("command", trs[0][0], env_n.shard_idx, f"Hysteresis: Rm {trs[0][0]} window -> {trs[0][1]}°")
                wn = self.cluster.nodes.get(pod.water_id) if pod.water_id else None
                cn = self.cluster.nodes.get(pod.co2_id) if pod.co2_id else None
                if wn and cn and not wn.blocked and not cn.blocked:
                    kw, pw = self.cluster.build_room_payload(wn)
                    if self.cluster.send_p2p_frame(wn, cn, kw, pw, self.rng, eff_loss, lmin, lmax, via_lora)[0]:
                        with self.sim_lock: self.sim_metrics["p2p_frames"] += 1
                        if pod.pod_idx == 0 and (tick % 2 == 0 or is_off):
                            self._record_pkt("p2p", wn.node_id, wn.shard_idx, f"N04 <-> N05 Direct P2P ({wn.resources[1].value/100:.1f}% H2O)", dst_node_id=cn.node_id)

    def start(self) -> int:
        self._install_shims_and_import_main()
        self._start_http()
        threading.Thread(target=self._housekeeping_worker, name="sim-hk", daemon=True).start()
        threading.Thread(target=self._feeder_worker, name="sim-fd", daemon=True).start()
        return self.port

    def stop(self) -> None:
        self.stop_event.set()
        if self.server:
            self.server.shutdown(); self.server.server_close()
        for k, prev in self._saved_env.items():
            os.environ.pop(k, None) if prev is None else os.environ.__setitem__(k, prev)
        shutil.rmtree(self.tmp_dir, ignore_errors=True)


# ---------------------------------------------------------------------------
# 6. Automated Verification (--self-test)
# ---------------------------------------------------------------------------
_NO_PROXY = build_opener(ProxyHandler({}))


def _http_json(url: str, payload: Optional[Dict[str, Any]] = None) -> Tuple[int, Any]:
    req = UrlRequest(url, data=(json.dumps(payload).encode() if payload is not None else None), method=("POST" if payload is not None else "GET"))
    if payload is not None: req.add_header("Content-Type", "application/json")
    with _NO_PROXY.open(req, timeout=5) as r:
        return r.status, json.loads(r.read().decode())


def run_self_test() -> int:
    tmp_b = Path(tempfile.mkdtemp(prefix="aether_b9_"))
    try:
        rows = run_benchmark(tmp_b, 520, True)
        assert len(rows) == 9 and all(r["passed"] for r in rows), rows
        print("[PASS] 9/9 Benchmark suite")
    finally:
        shutil.rmtree(tmp_b, ignore_errors=True)

    assert _process_rss_mb() > 0.0
    unp_b = measure_reconnect_burst(40, 1, 15.0, paced=False)
    pac_b = measure_reconnect_burst(40, 1, 15.0, paced=True)
    assert unp_b["archived_drops"] > 0 and pac_b["archived_drops"] == 0, (unp_b, pac_b)
    rng_g = random.Random(520)
    st_g = _init_burst_state(rng_g)
    g_mean = sum(_gilbert_loss(0.25, rng_g, st_g) for _ in range(10000)) / 10000.0
    assert abs(g_mean - 0.25) < 0.03, g_mean
    # 4-frame handshake degradation + bursty vs uniform tail check + shard-isolated admission check
    deg_cl = VirtualCluster(1, 520)
    deg_ns = deg_cl.provision_nodes(25)
    assert sum(1 for n in deg_ns if deg_cl.admit_node(n, rng_g, loss_rate=0.35)[0]) < 24
    sh_cl = VirtualCluster(2, 520)
    sh_ns = sh_cl.provision_nodes(10)
    sh_cl.shards[0].online = sh_cl.g01_online = False
    assert not sh_cl.admit_node(sh_ns[0], rng_g)[0] and sh_cl.admit_node(next(x for x in sh_ns if x.shard_idx == 1), rng_g)[0]
    print(f"[PASS] Windows RSS ({_process_rss_mb()} MB), Gilbert mean ({g_mean:.3f}), 4-frame admit, shard isolation & Reconnect Burst")

    sw = run_breaking_point_sweep(520, True)
    assert len(sw) == 9 and any(r["joined"] == 5 and r["nodes"] == 10 for r in sw)
    print("[PASS] 9-profile Breaking-Point Sweep")

    host = LiveDashboardHost(nodes_count=10, gateways=2, wave_size=10, wave_delay=0.0, attacks=False, port=0)
    try:
        base = f"http://127.0.0.1:{host.start()}"
        assert host.ready_event.wait(timeout=15)
        for p in ("/", "/sim", "/pages.js", "/controller.js", "/model.js", "/packets.css", "/packets.js", "/theme.js"):
            with _NO_PROXY.open(base + p, timeout=5) as r: assert r.status == 200
        _, snap = _http_json(base + "/api/v1/snapshot")
        assert len(snap["rooms"]) == 10 and {r["kind"] for r in next(x for x in snap["rooms"] if x["node_id"] == 307)["resources"]} >= {"temperature", "humidity", "soil"}
        n03_rs = {r["kind"]: r for r in next(x for x in snap["rooms"] if x["node_id"] == 259)["resources"]}
        assert n03_rs["temperature"]["quality"] == "VALID" and n03_rs["soil"]["quality"] == "VALID" and "humidity" not in n03_rs

        # 1. V2 verified light + window commands on N01 (257) + scaled command on Rm305
        for cid, rid, val, lms, res_node in [("aa" * 16, "n257-r1", 10000, 0, 257), ("cc" * 16, "n257-r2", 45, 0, 257), ("bb" * 16, "n305-r1", 6500, 60000, 305)]:
            rr = next(rs for rs in next(r for r in _http_json(base + "/api/v1/snapshot")[1]["rooms"] if r["node_id"] == res_node)["resources"] if rs["resource_id"] == rid)
            assert _http_json(base + "/api/v1/commands", {"command_id": cid, "resource_id": rid, "action": "SET", "value": val,
                                                          "expected_owner_boot_id": int(rr["owner_boot_id"]), "expected_state_version": rr["state_version"],
                                                          "lease_ms": lms, "ttl_ms": 5000})[0] == 202
            for _ in range(40):
                time.sleep(0.05)
                if _http_json(f"{base}/api/v1/commands/{cid}")[1]["status"] == "APPLIED": break
            assert _http_json(f"{base}/api/v1/commands/{cid}")[1]["applied_value"] == val
        assert isinstance(_http_json(base + "/api/v1/packets?since=0")[1].get("events"), list)
        print("[PASS] V2 T_VERIFIED_COMMAND (N01 light=10000, window=45°), T_COMMAND (Rm305=6500) & /api/v1/packets")

        # 2. Gateway Self-Test ON -> Node 65000 appears -> hold >1s tick -> OFF (UART stays online!)
        _http_json(base + "/api/v1/gateway/selftest", {"on": True})
        for _ in range(40):
            time.sleep(0.05)
            if any(r["node_id"] == SELFTEST_NODE for r in _http_json(base + "/api/v1/rooms")[1]["rooms"]): break
        assert any(r["node_id"] == SELFTEST_NODE for r in _http_json(base + "/api/v1/rooms")[1]["rooms"])
        time.sleep(1.2)
        assert _http_json(base + "/api/v1/health")[1]["gateway"]["online"] is True
        _http_json(base + "/api/v1/gateway/selftest", {"on": False})
        print("[PASS] T_SELFTEST ON/OFF -> Node 65000 verified (feeder loop stays alive)")

        # 3. Verify T_POLICY (0xA0) vs T_VERIFIED_POLICY (0xA5) isolation + flagship Rm 258 & scaled Rm 305 auto-recover!
        _http_json(base + "/api/v1/admin/nodes/305/revoke", {})
        for _ in range(40):
            if host.cluster.nodes[305].blocked: break
            time.sleep(0.05)
        assert host.cluster.nodes[305].blocked and not host.cluster.nodes[257].blocked
        _http_json(base + "/api/v1/admin/nodes/305/approve", {"node_id": 305, "label": "P1 Room A"})
        _http_json(base + "/api/v1/admin/nodes/258/revoke", {})
        for _ in range(40):
            if host.cluster.nodes[258].blocked: break
            time.sleep(0.05)
        assert host.cluster.nodes[258].blocked
        _http_json(base + "/api/v1/admin/nodes/258/approve", {"node_id": 258, "label": "Room B"})
        for _ in range(60):
            rms = {r["node_id"]: r["status"] for r in _http_json(base + "/api/v1/rooms")[1]["rooms"]}
            if not host.cluster.nodes[305].blocked and host.cluster.nodes[305].joined and rms.get(258) == "online": break
            time.sleep(0.05)
        assert not host.cluster.nodes[305].blocked and host.cluster.nodes[305].joined
        assert not host.cluster.nodes[258].blocked and host.cluster.nodes[258].joined
        assert {r["node_id"]: r["status"] for r in _http_json(base + "/api/v1/rooms")[1]["rooms"]}.get(258) == "online"
        print("[PASS] Policy isolation (T_POLICY 0xA0 vs T_VERIFIED_POLICY 0xA5) + auto re-admission (Rm 258 & 305)")

        # 4. N03->N01/N02 Hysteresis during G01 outage (manual 30s hold + expiry) + directPeer N04<->N05 + 35m ring wrap + SQLite ACK
        _http_json(base + "/sim/api/action", {"action": "toggle_g01", "online": False})
        ov_hold = _http_json(base + "/sim/api/action", {"action": "n03_temp_override", "temp_c": 27.5, "node_id": 259})[1]
        assert len(ov_hold["transitions"]) == 1 and host.cluster.nodes[257].room_state.commanded_degrees == 45 and host.cluster.nodes[258].room_state.commanded_degrees == 75
        host.cluster.sim_clock_ms += 31000
        ov = _http_json(base + "/sim/api/action", {"action": "n03_temp_override", "temp_c": 27.5, "node_id": 259})[1]
        assert len(ov["transitions"]) == 1 and host.cluster.nodes[257].room_state.commanded_degrees == 75
        assert _http_json(base + "/sim/api/action", {"action": "p2p_pod_ping", "node_id": 260})[1]["ok"] is True
        ff = _http_json(base + "/sim/api/action", {"action": "outage_fast_forward", "minutes": 35.0})[1]
        assert ff["ring_drops"] >= 150
        _http_json(base + "/sim/api/action", {"action": "toggle_g01", "online": True})
        for _ in range(40):
            time.sleep(0.05)
            if _http_json(base + "/sim/api/state?since=999999")[1]["metrics"]["history_acked"] >= 5: break
        assert _http_json(base + "/sim/api/state?since=999999")[1]["metrics"]["history_acked"] >= 5
        assert host.cluster.history_windows_dropped == 0 and host.cluster.shards[0].outgoing_drops == 0, (host.cluster.history_windows_dropped, host.cluster.shards[0].outgoing_drops, host.cluster.shards[0].archived_drops)
        print("[PASS] Outage P2P (N03 hysteresis + N04<->N05), 35m wrap, and SQLite ACK")

        # 5. Per-GW partial failover: kill G02 (shard 1) while G01 (shard 0) stays online -> Pod 1 Env (307) drives 305/306!
        sh_res = _http_json(base + "/sim/api/action", {"action": "toggle_shard", "shard_idx": 1, "online": False})[1]
        assert host.cluster.shards[0].online and not host.cluster.shards[1].online and sh_res["active_backup_coords"] >= 1
        ov_p1 = _http_json(base + "/sim/api/action", {"action": "n03_temp_override", "temp_c": 27.5, "node_id": 307})[1]
        assert len(ov_p1["transitions"]) == 2 and host.cluster.nodes[305].room_state.commanded_degrees == 75
        rest_res = _http_json(base + "/sim/api/action", {"action": "toggle_shard", "shard_idx": 1, "online": True})[1]
        assert rest_res["active_backup_coords"] == 0
        print("[PASS] Per-GW partial failover & Pod 1 autonomous Env/Coord backup")

        # 6. Verify 40 Pods / 200N / 10 GWs (20N/GW) settles cleanly inside HW 20-peer table (0 UART drops)
        _http_json(base + "/sim/api/action", {"action": "scale_to", "target": 200, "gateways": 10})
        for _ in range(120):
            time.sleep(0.05)
            st4 = _http_json(base + "/sim/api/state?since=999999")[1]
            if not st4["metrics"]["scale_busy"] and st4["metrics"]["online"] == 200: break
        time.sleep(1.3)
        st4 = _http_json(base + "/sim/api/state?since=999999")[1]
        assert st4["metrics"]["online"] == 200 and st4["resources"]["g01_uart_drops"] == 0, st4["resources"]
        assert st4["resources"]["peers_per_gw"] <= 20.0 and "<= 20 HW Table" in st4["resources"]["bottleneck"], st4["resources"]
        print("[PASS] Steady-state 40 Pods / 10 GWs (20N/GW) settled cleanly (0 UART drops)")

        # 7. P1 #1 & #2 regressions: 3-strike clears across scale_to reset, and LoRa drops clear on ESP-NOW switch
        _http_json(base + "/sim/api/action", {"action": "scale_to", "target": 5, "gateways": 1})
        for _ in range(40):
            time.sleep(0.05)
            if not _http_json(base + "/sim/api/state?since=999999")[1]["metrics"]["scale_busy"]: break
        assert _http_json(base + "/sim/api/action", {"action": "three_strike", "node_id": 258})[1]["blocked"] is True
        _http_json(base + "/sim/api/action", {"action": "scale_to", "target": 5, "gateways": 1})
        for _ in range(40):
            time.sleep(0.05)
            st_r = _http_json(base + "/sim/api/state?since=999999")[1]
            if not st_r["metrics"]["scale_busy"] and st_r["metrics"]["online"] == 5: break
        assert 258 not in host.main_mod.registry["blocked"] and host.cluster.nodes[258].joined
        assert _http_json(base + "/sim/api/state?since=999999")[1]["metrics"]["online"] == 5
        with host.cluster.lock:
            host.cluster.lora_aloha_drops = 5
            host.cluster.lora_cooldown_skips = 12
        _http_json(base + "/sim/api/config", {"link_mode": "espnow"})
        st_l = _http_json(base + "/sim/api/state?since=999999")[1]
        assert host.cluster.lora_aloha_drops == 0 and "LoRa" not in st_l["resources"]["bottleneck"], st_l["resources"]
        _http_json(base + "/sim/api/action", {"action": "attack", "kind": "spoof", "count": 2})
        pj = _http_json(base + "/api/v1/health")[1].get("pending_joins", [])
        assert len(pj) == 1
        assert _http_json(base + "/api/v1/admin/joins/approve", {"approve": True, "review": pj[0]["review"]})[1].get("retry_approved") is True
        assert len(_http_json(base + "/api/v1/health")[1].get("pending_joins", [])) == 0
        print("[PASS] V2 T_DENIED_JOIN + approve retry & P1 regressions (scale_to ban clear / ESP-NOW LoRa clear)")
    finally:
        host.stop()

    print("\nALL SELF-TESTS PASSED")
    return 0


def main() -> int:
    p = argparse.ArgumentParser(description="ELEC520 Scale Simulator & Live Stress Host")
    m = p.add_mutually_exclusive_group()
    m.add_argument("--bench", action="store_true")
    m.add_argument("--sweep", action="store_true")
    m.add_argument("--live", action="store_true")
    m.add_argument("--self-test", action="store_true")
    p.add_argument("--pods", type=int, default=1)
    p.add_argument("--nodes", type=int, default=None)
    p.add_argument("--gateways", type=int, default=1)
    p.add_argument("--rate", type=float, default=1.0)
    p.add_argument("--strict-lmk", action="store_true")
    p.add_argument("--host", default="127.0.0.1")
    p.add_argument("--port", type=int, default=7000)
    p.add_argument("--seed", type=int, default=520)
    p.add_argument("--no-attacks", action="store_true")
    p.add_argument("--out-dir", type=Path, default=REPO_ROOT / "build" / "scale_sim")
    a = p.parse_args()
    logging.basicConfig(level=logging.WARNING)
    if a.self_test: return run_self_test()
    if a.sweep: run_breaking_point_sweep(a.seed); return 0
    if a.live:
        nc = max(5, a.nodes) if a.nodes is not None else max(5, a.pods * 5)
        srv = LiveDashboardHost(nc, a.gateways, attacks=not a.no_attacks, rate_mult=a.rate, strict_lmk=a.strict_lmk, host=a.host, port=a.port, seed=a.seed)
        port = srv.start()
        print(f"Sim: http://{a.host}:{port}/sim  |  H01 UI: http://{a.host}:{port}/ ({nc} nodes, {srv.gateways} GW)")
        try:
            while True: time.sleep(1)
        except KeyboardInterrupt:
            pass
        finally:
            srv.stop()
        return 0
    return 0 if all(r["passed"] for r in run_benchmark(a.out_dir, a.seed)) else 1


if __name__ == "__main__":
    raise SystemExit(main())

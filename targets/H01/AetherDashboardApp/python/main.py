# Join the target-specific pieces at the application entry point. Bench margin note from Liam.
"""AETHER Room Dashboard - UNO Q Linux side (Arduino App Lab entry point).

What this file does
-------------------
* Serves the dashboard page (assets/index.html) on port 7000 via the WebUI Brick.
* Serves the project /api/v1 API that the dashboard uses (same origin, same port).
* Talks to the gateway ESP32-C6 over the UNO Q's D0/D1 UART. The UNO Q
  microcontroller (sketch/sketch.ino) is only a byte pipe: it forwards UART
  bytes to Python as hex with Bridge.notify("gw_rx", hex) and writes what
  Python sends with Bridge.call("gw_tx", hex).

G01 uses M15 framing (targets/G01/m15_serial.cpp). Each COBS frame ends in
0x00 and contains the following big-endian envelope
version u8=1 | type u8 | length u16 | seq u32 | payload <= 256 | CRC32C u32.
The record layouts match targets/G01/main.cpp.

The gateway verifies production radio telemetry before relaying it with a
wired HMAC. H01 owns the admission roster and verifies proof of possession.
"""

import hmac
import json
import os
import queue
import re
import sqlite3
import struct
import threading
import time
from collections import deque

from fastapi import Request
from fastapi.responses import JSONResponse

from arduino.app_utils import App, Bridge, Logger
from arduino.app_bricks.web_ui import WebUI
from admission import ROOM_IDS, load_authority
from history_store import decode_history, store_batch

logger = Logger("aether")

# --------------------------------------------------------------------------
# Configuration
# --------------------------------------------------------------------------
# True: a node that the gateway has verified appears on the dashboard
# automatically (named with the room label it reports). Nodes removed with the
# REMOVE button stay hidden until they are registered again with
# "ADD ESP-NOW NODE". False: only manually registered nodes are shown.
AUTO_ADD_VERIFIED_NODES = True

GATEWAY_OFFLINE_S = 6.0     # no line from the gateway for this long -> gateway offline
NODE_OFFLINE_S = 30.0       # no verified record from a node for this long -> room offline
PRODUCTION_OFFLINE_S = 5.0  # authenticated phase 3 rooms send one-second heartbeats
PRODUCTION_SUSPECT_S = 3.0
RESOURCE_STALE_S = 60.0     # a value older than this is reported as STALE
POLICY_RESEND_S = 10.0      # how often the blocked-node list is re-sent to the gateway
POLICY_FAST_RESEND_S = 2.0  # fast retry until gateway reports security_ready
SCAN_INTERVAL_S = 5.0       # active scan interval while provisioned nodes are missing/offline
COMMAND_GRACE_S = 5.0       # extra time after ttl_ms before a command is reported UNKNOWN
MAX_TTL_MS = 10000          # contract: web command TTL maximum 10 s
MAX_ENCODED = 600           # longest COBS frame accepted (M15 max is ~272 bytes)
TX_CHUNK = 120              # hex characters per Bridge.call (MCU RPC buffer is 256 bytes)
LABEL_MAX = 48
SELFTEST_NODE = 65000       # simulated room produced by the gateway's self-test mode

WRITABLE_KINDS = {"light", "cover", "setpoint"}
QUALITIES = {"VALID", "STALE", "INVALID", "UNSYNCED"}
STATUSES = {
    "OK", "QUEUED", "APPLIED", "REJECTED_AUTH", "REJECTED_STALE", "REJECTED_RANGE",
    "EXPIRED", "BUSY", "UNKNOWN", "STORAGE_FAULT", "UNSUPPORTED", "INVALID_MESSAGE", "INHIBITED",
}
ACTIONS = {"SET", "STOP", "ARM", "DISARM", "SET_THRESHOLD"}
COMMAND_FIELDS = {
    "command_id", "resource_id", "action", "value", "expected_owner_boot_id",
    "expected_state_version", "lease_ms", "ttl_ms",
}
CMD_ID_RE = re.compile(r"^[0-9a-f]{32}$")
RES_ID_RE = re.compile(r"^n(\d{1,5})-r(\d{1,5})$")
U64_MAX = 2**64 - 1


def _pick_data_dir():
    for path in (os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "data"), "/tmp/aether"):
        try:
            os.makedirs(path, exist_ok=True)
            probe = os.path.join(path, ".write_test")
            with open(probe, "w") as fh:
                fh.write("ok")
            os.remove(probe)
            return path
        except OSError:
            continue
    return "/tmp"


DATA_DIR = _pick_data_dir()
REGISTRY_FILE = os.path.join(DATA_DIR, "registry.json")
HISTORY_FILE = os.path.join(DATA_DIR, "bridge_history.sqlite3")
_APP_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
admission = None
admission_path = os.environ.get("ELEC520_ADMISSION_FILE")
if not admission_path:
    _default_admission = os.path.join(_APP_ROOT, "keys", "admission_roster.json")
    if os.path.isfile(_default_admission):
        admission_path = _default_admission
if admission_path:
    try:
        admission = load_authority(admission_path)
    except (OSError, ValueError, TypeError, KeyError):
        logger.warning("Room admission disabled because the private roster could not be loaded.")
bridge_key = None
bridge_key_path = os.environ.get("ELEC520_BRIDGE_KEY_FILE")
if not bridge_key_path:
    _default_bridge_key = os.path.join(_APP_ROOT, "keys", "bridge_key.txt")
    if os.path.isfile(_default_bridge_key):
        bridge_key_path = _default_bridge_key
if bridge_key_path:
    try:
        with open(bridge_key_path, encoding="ascii") as key_file:
            key = bytes.fromhex(key_file.read(128).strip())
            if len(key) != 32 or not any(key) or key_file.read(1):
                raise ValueError("invalid bridge key length")
            bridge_key = key
    except (OSError, ValueError):
        logger.warning("Authenticated bridge traffic disabled because the private key could not be loaded.")

# --------------------------------------------------------------------------
# State (all guarded by `lock`)
# --------------------------------------------------------------------------
lock = threading.RLock()
started_mono = time.monotonic()

registry = {"revision": 0, "nodes": {}, "blocked": [], "strikes": {},
            "pending_joins": {}, "denial_cursor": [0, 0]}
nodes = {}            # node_id -> live node record (not persisted)
last_telemetry = {}   # <= 3 room IDs -> last accepted (monotonic boot, sequence)
commands = {}         # command_id -> command record
events = deque(maxlen=300)
event_seq = 0
gateway = {
    "last_seen": None, "online": False, "fw": "", "boot": "", "uptime_ms": 0,
    "security_ready": None, "selftest": False, "stats": {}, "verified_clock": None,
}
link = {
    "frames_ok": 0, "cobs_errors": 0, "bad_length": 0, "bad_version": 0, "crc_errors": 0,
    "seq_gaps": 0, "bad_fields": 0, "unknown_type": 0, "overflow": 0, "bad_hex": 0,
    "blocked_dropped": 0, "tx_frames": 0, "tx_errors": 0, "tx_drops": 0,
    "bridge_auth_dropped": 0, "telemetry_replayed": 0, "history_drops": 0, "history_acks": 0,
}
_last_policy_sent = 0.0
_last_scan_sent = 0.0
_scan_seq = 0
_reject_last = {}     # (node, why) -> monotonic time of last terminal message


def add_event(level, text):
    """Append a line for the dashboard terminal (GET /api/v1/gateway/log)."""
    global event_seq
    with lock:
        event_seq += 1
        events.append({"seq": event_seq, "time": time.time(), "level": level, "text": text})
    logger.info(f"[{level}] {text}")


def load_registry():
    global registry
    try:
        with open(REGISTRY_FILE, "r", encoding="utf-8") as fh:
            data = json.load(fh)
        if isinstance(data, dict) and isinstance(data.get("nodes"), dict):
            registry = {
                "revision": int(data.get("revision", 0)),
                "nodes": data["nodes"],
                "pending_joins": data.get("pending_joins", {}),
                "denial_cursor": data.get("denial_cursor", [0, 0]),
                "blocked": [int(n) for n in data.get("blocked", []) if 0 <= int(n) <= 65535],
                "strikes": {str(n): data["strikes"][str(n)] for n in ROOM_IDS
                            if isinstance(data.get("strikes"), dict) and str(n) in data["strikes"]},
            }
    except FileNotFoundError:
        pass
    except (OSError, ValueError, TypeError) as exc:
        logger.warning(f"Registry file unreadable, starting empty: {exc}")


def save_registry():
    tmp = REGISTRY_FILE + ".tmp"
    try:
        with open(tmp, "w", encoding="utf-8") as fh:
            json.dump(registry, fh, indent=1)
            fh.flush()
            os.fsync(fh.fileno())
        os.replace(tmp, REGISTRY_FILE)
        return True
    except OSError as exc:
        logger.warning(f"Could not save registry: {exc}")
        return False


# --------------------------------------------------------------------------
# UART link: UNO Q -> gateway
# --------------------------------------------------------------------------
# ---- M15 serial_link framing (must match targets/G01/m15_serial.cpp) ----
LINK_VERSION = 1
MAX_PAYLOAD = 256

# Record types (envelope `type`); must match targets/G01/main.cpp. Type 0x01 is
# reserved by COMMS home::serial::wrapSealed for forwarded sealed frames.
T_SEALED_FRAME = 0x01
T_HELLO, T_GW_STATUS = 0x20, 0x21
T_NODE_INFO, T_RESOURCE, T_VALUE, T_HEARTBEAT = 0x30, 0x31, 0x32, 0x33
T_COMMAND_RESULT, T_REJECT, T_LOG = 0x34, 0x35, 0x36
T_ADMISSION_RX = 0x37
T_VERIFIED_TELEMETRY, T_VERIFIED_HISTORY = 0x38, 0x39
T_VERIFIED_STATUS, T_VERIFIED_RESULT = 0x3A, 0x3B
T_DENIED_JOIN = 0x3C
DENIAL = struct.Struct(">QIH6sB")
T_POLICY, T_COMMAND, T_SELFTEST = 0xA0, 0xA1, 0xA2
T_ADMISSION_TX = 0xA3
T_HISTORY_ACK, T_VERIFIED_POLICY = 0xA4, 0xA5
T_VERIFIED_COMMAND = 0xA6
T_SCAN_REQ = 0xA7

STATUS_NAMES = [
    "OK", "QUEUED", "APPLIED", "REJECTED_AUTH", "REJECTED_STALE", "REJECTED_RANGE", "EXPIRED",
    "BUSY", "UNKNOWN", "STORAGE_FAULT", "UNSUPPORTED", "INVALID_MESSAGE", "INHIBITED",
]
QUALITY_NAMES = ["VALID", "STALE", "INVALID", "UNSYNCED"]
LOG_LEVELS = ["INFO", "WARN", "ERROR"]
ACTION_CODES = {"SET": 1, "STOP": 2, "ARM": 3, "DISARM": 4, "SET_THRESHOLD": 5}


def _make_crc32c_table():
    table = []
    for i in range(256):
        c = i
        for _ in range(8):
            c = (c >> 1) ^ (0x82F63B78 if c & 1 else 0)
        table.append(c)
    return table


_CRC32C = _make_crc32c_table()


def crc32c(data):
    crc = 0xFFFFFFFF
    for b in data:
        crc = _CRC32C[(crc ^ b) & 0xFF] ^ (crc >> 8)
    return crc ^ 0xFFFFFFFF


def cobs_encode(data):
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


def cobs_decode(data):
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


assert crc32c(b"123456789") == 0xE3069283   # CRC32C check value


class Reader:
    """Bounded big-endian reader for record payloads."""

    def __init__(self, data):
        self.d, self.p = data, 0

    def take(self, fmt):
        size = struct.calcsize(fmt)
        if self.p + size > len(self.d):
            raise ValueError("record too short")
        values = struct.unpack_from(fmt, self.d, self.p)
        self.p += size
        return values if len(values) > 1 else values[0]

    def raw(self, n):
        if self.p + n > len(self.d):
            raise ValueError("record too short")
        chunk = self.d[self.p:self.p + n]
        self.p += n
        return chunk

    def str8(self):
        return self.raw(self.take(">B")).decode("utf-8", "replace")

    def end(self):
        if self.p != len(self.d):
            raise ValueError("unexpected trailing bytes")


# ---- record decoders: binary payload -> dict used by the handlers ----
def d_hello(r):
    boot = r.take(">Q")
    return {"t": "hello", "boot": boot, "fw": r.str8()}


def d_gw_status(r):
    up, boot, flags, rx, ok, rej, con, qd, le = r.take(">IQBIIIIII")
    return {"t": "gw", "up": up, "boot": boot, "sec": bool(flags & 1), "st": bool(flags & 2),
            "rx": rx, "ok": ok, "rej": rej, "con": con, "qd": qd, "le": le, "fw": r.str8()}


def d_node(r):
    node, boot, rev = r.take(">HQI")
    return {"t": "node", "node": node, "boot": boot, "rev": rev, "room": r.str8(), "fw": r.str8()}


def d_resource(r):
    node, res, prov, flags, scale, lo, hi = r.take(">HHHBiii")
    return {"t": "res", "node": node, "res": res, "prov": prov, "access": "RW" if flags & 1 else "R",
            "scale": scale, "min": lo, "max": hi, "kind": r.str8(), "label": r.str8(), "unit": r.str8()}


def d_value(r):
    node, res, q, has, value, sv = r.take(">HHBBiI")
    if q >= len(QUALITY_NAMES):
        raise ValueError("unknown quality")
    return {"t": "val", "node": node, "res": res, "q": QUALITY_NAMES[q], "v": value if has else None, "sv": sv}


def d_heartbeat(r):
    node, boot, rssi = r.take(">HQb")
    return {"t": "hb", "node": node, "boot": boot, "rssi": rssi}


def d_result(r):
    cmd = r.raw(16).hex()
    status, value, sv = r.take(">HiI")
    if status >= len(STATUS_NAMES):
        raise ValueError("unknown status")
    return {"t": "result", "cmd": cmd, "st": STATUS_NAMES[status], "v": value, "sv": sv, "detail": r.str8()}


def d_verified_result(r):
    node, boot = r.take(">HQ")
    msg = d_result(r)
    return dict(msg, verified_node=node, verified_boot=str(boot))


def d_reject(r):
    has, node = r.take(">BH")
    mac = ":".join(f"{b:02x}" for b in r.raw(6))
    return {"t": "rej", "node": node if has else None, "mac": mac, "why": r.str8()}


def d_log(r):
    level = r.take(">B")
    return {"t": "log", "lvl": LOG_LEVELS[level] if level < len(LOG_LEVELS) else "INFO", "msg": r.str8()}


def d_telemetry(r):
    node, boot, sequence, kind = r.take(">HQIB")
    values = ()
    if node not in ROOM_IDS or not boot:
        raise ValueError("invalid production node identity")
    if node == 259 and kind == 1:
        flags, temperature, humidity, soil = r.take(">BihH")
        if (flags & ~3 or soil > 4095 or (flags & 1 and not -4000 <= temperature <= 8500)
                or (flags & 2 and not 0 <= humidity <= 10000)):
            raise ValueError("invalid environment reading")
        values = (temperature if flags & 1 else None, humidity if flags & 2 else None, soil)
    elif node == 260 and kind == 1:
        flags, water_level, light_lx, _ = r.take(">BihH")
        if (flags & ~3 or (flags & 1 and not 0 <= water_level <= 10000)
                or (flags & 2 and not 0 <= light_lx <= 32767)):
            raise ValueError("invalid node 4 reading")
        values = (water_level if flags & 1 else None, light_lx if flags & 2 else None)
    elif node == 261 and kind == 1:
        flags, temperature, co2_ppm, _ = r.take(">BihH")
        if (flags & ~3 or (flags & 1 and not -4000 <= temperature <= 8500)
                or (flags & 2 and not 0 <= co2_ppm <= 10000)):
            raise ValueError("invalid node 5 reading")
        values = (temperature if flags & 1 else None, co2_ppm if flags & 2 else None)
    elif node in (257, 258) and kind == 2:
        flags, window, light_version, window_version = r.take(">BHII")
        # Older room firmware only sends the light bit. Bit 1 requires a ready CH0 driver.
        if flags & ~3 or window > 180 or (flags & 2 and not 15 <= window <= 75):
            raise ValueError("invalid room state")
        values = ((flags & 1) * 10000, window, light_version, window_version, bool(flags & 2))
    elif kind != 3:
        raise ValueError("unsupported production telemetry kind")
    return {"t": "telemetry", "node": node, "boot": boot, "seq": sequence, "kind": kind, "values": values}


DECODERS = {
    T_HELLO: d_hello, T_GW_STATUS: d_gw_status, T_NODE_INFO: d_node, T_RESOURCE: d_resource,
    T_VALUE: d_value, T_HEARTBEAT: d_heartbeat, T_COMMAND_RESULT: d_result, T_REJECT: d_reject,
    T_LOG: d_log, T_VERIFIED_TELEMETRY: d_telemetry,
    T_VERIFIED_STATUS: d_gw_status, T_VERIFIED_RESULT: d_verified_result,
}

# --------------------------------------------------------------------------
# UART link: UNO Q -> gateway
# --------------------------------------------------------------------------
tx_queue = queue.Queue(maxsize=200)
history_queue = queue.Queue(maxsize=32)
_tx_seq = 0

# Metadata only. Never retain packet bodies, credentials or admission proofs here.
packet_stream = os.urandom(8).hex()
packet_log = deque(maxlen=512)
packet_id = 0
TX_NAMES = {T_VERIFIED_POLICY: "Policy", T_VERIFIED_COMMAND: "Command",
            T_SCAN_REQ: "Scan", T_HISTORY_ACK: "History ACK", T_ADMISSION_TX: "Admission"}


def record_packet(kind, size, node=None, outbound=False, sequence=None):
    global packet_id
    with lock:
        packet_id += 1
        packet_log.append({"id": packet_id, "ms": int(time.monotonic() * 1000),
                           "kind": kind, "bytes": size, "node": node,
                           "out": outbound, "seq": sequence})


def api_packets(since: int = 0):
    with lock:
        now = int(time.monotonic() * 1000)
        # Keep a short initial history. A slow client can explicitly detect gaps.
        cursor = since if 0 < since <= packet_id else max(0, packet_id - 80)
        events = []
        for packet in reversed(packet_log):
            if packet["id"] <= cursor or now - packet["ms"] >= 30000:
                break
            events.append(packet)
        events.reverse()
        return {"stream": packet_stream, "next": packet_id, "now": now, "events": events}


_tx_seq_lock = threading.Lock()


def frame_envelope(rtype, payload):
    global _tx_seq
    with _tx_seq_lock:
        seq = _tx_seq
        _tx_seq = (_tx_seq + 1) & 0xFFFFFFFF
    body = struct.pack(">BBHI", LINK_VERSION, rtype, len(payload), seq) + payload
    return cobs_encode(body + struct.pack(">I", crc32c(body))) + b"\x00"


def send_record(rtype, payload):
    if len(payload) > MAX_PAYLOAD:
        raise ValueError("payload too large")
    try:
        tx_queue.put_nowait((rtype, frame_envelope(rtype, payload).hex()))
        return True
    except queue.Full:
        link["tx_drops"] += 1
        return False


def bridge_tag(purpose, payload):
    return hmac.digest(bridge_key, b"ELEC520 bridge " + purpose + b" v1\0" + payload, "sha256")


def production_node_allowed(node):
    return admission is not None and admission.provisioned(node) and node not in registry["blocked"]


def queue_history(payload):
    node = struct.unpack_from(">H", payload)[0]
    key, body = decode_history(payload, 3 if node == 259 else 2)
    with lock:
        if not production_node_allowed(node):
            link["blocked_dropped"] += 1
            return
        try:
            history_queue.put_nowait((key, body))
            return True
        except queue.Full:
            link["history_drops"] += 1


def commit_history_batch(records):
    with lock:
        allowed = [(key, body) for key, body in records if production_node_allowed(key[0])]
    if not allowed:
        return
    try:
        committed = store_batch(HISTORY_FILE, allowed)
    except sqlite3.Error:
        committed = []
    with lock:
        link["history_drops"] += len(allowed) - len(committed)
        for key in committed:
            if not production_node_allowed(key[0]):
                continue
            payload = struct.pack(">HQI", key[0], int(key[1]), key[2])
            if send_record(T_HISTORY_ACK, payload + bridge_tag(b"storage", payload)):
                link["history_acks"] += 1


def history_worker():
    while True:
        # Drain an existing backlog without waiting for a batch to fill.
        batch = [history_queue.get()]
        for _ in range(15):
            try:
                batch.append(history_queue.get_nowait())
            except queue.Empty:
                break
        commit_history_batch(batch)


def tx_worker():
    last_error_log = 0.0
    while True:
        rtype, hex_frame = tx_queue.get()
        try:
            for i in range(0, len(hex_frame), TX_CHUNK):
                Bridge.call("gw_tx", hex_frame[i:i + TX_CHUNK], timeout=3)
            link["tx_frames"] += 1
            if rtype in TX_NAMES:
                record_packet(TX_NAMES[rtype], len(hex_frame) // 2, outbound=True)
        except Exception as exc:  # Bridge errors are not typed
            link["tx_errors"] += 1
            if time.monotonic() - last_error_log > 30:
                last_error_log = time.monotonic()
                logger.warning(f"Could not write to the gateway UART via the MCU: {exc}")


def send_policy():
    global _last_policy_sent
    with lock:
        rev = registry["revision"] & 0xFFFFFFFF
        blocked = sorted(registry["blocked"])
    _last_policy_sent = time.monotonic()
    legacy = blocked[:64]
    send_record(T_POLICY, struct.pack(">IB", rev, len(legacy)) + b"".join(struct.pack(">H", n) for n in legacy))
    if bridge_key is not None:
        production = [node for node in blocked if node in ROOM_IDS]
        payload = struct.pack(">IB", rev, len(production)) + b"".join(struct.pack(">H", n) for n in production)
        send_record(T_VERIFIED_POLICY, payload + bridge_tag(b"policy", payload))


def join_identity(node, mac):
    return f"{node}-{mac.hex()}"


def hold_join(node, mac, reason, source):
    # This is a claim, never a peer or a revocation of the real node with this ID.
    pending = registry["pending_joins"]
    identity = join_identity(node, mac)
    if identity in pending:
        item = pending[identity]
        item.update(count=item["count"] + 1, source=source, last=time.time())
        return
    if len(pending) >= 64:
        link["blocked_dropped"] += 1
        return  # Never evict an unreviewed identity to make space.
    pending[identity] = {"node": node, "mac": mac.hex(":").upper(), "source": source,
                         "reason": reason, "count": 1, "last": time.time(),
                         "review": os.urandom(12).hex()}
    save_registry()
    add_event("WARN", f"Blocked join from claimed node {node} on {source}. Manual review required.")


def denied_join(payload):
    if len(payload) != DENIAL.size + 32 or bridge_key is None or not hmac.compare_digest(
            bridge_tag(b"denied", payload[:-32]), payload[-32:]):
        link["bridge_auth_dropped"] += 1
        return
    boot, serial, node, mac, radio = DENIAL.unpack(payload[:-32])
    if not boot or not serial or node < 2 or not any(mac) or mac[0] & 1 or radio not in (1, 2):
        link["bad_fields"] += 1
        return
    with lock:
        if [boot, serial] <= registry["denial_cursor"]:
            return
        registry["denial_cursor"] = [boot, serial]
        hold_join(node, mac, "Radio credentials rejected", "ESP-NOW" if radio == 1 else "LoRa")


def record_failed_proof(node):
    strikes = registry["strikes"]
    count = min(3, strikes.get(str(node), {}).get("count", 0) + 1)
    reason = "radio-authenticated admission proof rejected"
    strikes[str(node)] = {"count": count, "time": time.time(), "reason": reason}
    blocked = count == 3
    if blocked:
        registry["blocked"].append(node)
        registry["revision"] += 1
        nodes.pop(node, None)
        admission.set_blocked(registry["blocked"])
    save_registry()
    add_event("WARN", f"Node {node}: {reason} ({count}/3)." + (" Blocked pending operator clearance." if blocked else ""))
    if blocked:
        send_policy()


def send_command_record(cmd_id, node, res, action, value, boot, sv, lease, ttl, bridge_deadline=None):
    payload = bytes.fromhex(cmd_id) + struct.pack(
        ">HHHiQIII", node, res, ACTION_CODES[action], value, int(boot), sv, lease, ttl)
    if bridge_deadline is None:
        return send_record(T_COMMAND, payload)
    payload += struct.pack(">QI", *bridge_deadline)
    return send_record(T_VERIFIED_COMMAND, payload + bridge_tag(b"command", payload))


def send_selftest(on):
    return send_record(T_SELFTEST, bytes([1 if on else 0]))


def _missing_provisioned_nodes():
    if admission is None:
        return []
    with lock:
        blocked = set(registry["blocked"])
        return sorted(
            nid for nid in ROOM_IDS
            if admission.provisioned(nid) and nid not in blocked and not _node_online(nodes.get(nid))
        )


def send_scan_request():
    global _last_scan_sent, _scan_seq
    if bridge_key is None:
        return False
    _last_scan_sent = time.monotonic()
    with lock:
        _scan_seq = (_scan_seq + 1) & 0xFFFFFFFF
        payload = struct.pack(">I", _scan_seq)
    return send_record(T_SCAN_REQ, payload + bridge_tag(b"scan", payload))


# --------------------------------------------------------------------------
# UART link: gateway -> UNO Q
# --------------------------------------------------------------------------
_rx_buf = bytearray()
_rx_lock = threading.Lock()
_rx_last_seq = None


def on_gw_rx(chunk):
    """Bridge callback: UART bytes from the gateway as hex text (any chunk size)."""
    if isinstance(chunk, (bytes, bytearray)):
        chunk = chunk.decode("ascii", "replace")
    try:
        data = bytes.fromhex(str(chunk))
    except ValueError:
        link["bad_hex"] += 1
        return
    frames = []
    with _rx_lock:
        _rx_buf.extend(data)
        while True:
            end = _rx_buf.find(0)
            if end < 0:
                break
            frames.append(bytes(_rx_buf[:end]))
            del _rx_buf[:end + 1]
        if len(_rx_buf) > MAX_ENCODED:
            _rx_buf.clear()
            link["overflow"] += 1
    for encoded in frames:
        try:
            handle_frame(encoded)
        except Exception as exc:  # never let one bad frame kill the Bridge thread
            link["bad_fields"] += 1
            logger.warning(f"Gateway frame failed: {exc}")


def handle_frame(encoded):
    global _rx_last_seq
    if not encoded:
        return
    if len(encoded) > MAX_ENCODED:
        link["overflow"] += 1
        return
    try:
        dec = cobs_decode(encoded)
    except ValueError:
        link["cobs_errors"] += 1
        return
    if len(dec) < 12:
        link["bad_length"] += 1
        return
    version, rtype, length, seq = struct.unpack_from(">BBHI", dec)
    if version != LINK_VERSION:
        link["bad_version"] += 1
        return
    if length > MAX_PAYLOAD or len(dec) != 8 + length + 4:
        link["bad_length"] += 1
        return
    if struct.unpack_from(">I", dec, len(dec) - 4)[0] != crc32c(dec[:-4]):
        link["crc_errors"] += 1
        return
    if _rx_last_seq is not None and seq != ((_rx_last_seq + 1) & 0xFFFFFFFF) and seq != 0:
        link["seq_gaps"] += 1
    _rx_last_seq = seq
    link["frames_ok"] += 1
    payload = dec[8:8 + length]
    if rtype == T_DENIED_JOIN:
        denied_join(payload)
        return
    if rtype == T_ADMISSION_RX:
        if bridge_key is not None:
            payload, tag = payload[:-32], payload[-32:]
            if not hmac.compare_digest(tag, bridge_tag(b"admission", payload)):
                link["bridge_auth_dropped"] += 1
                return
        with lock:
            if admission is not None:
                mac = payload[:6]
                record = payload[6:]
                if not ((len(record) == 19 and record[0] == 1) or
                        (len(record) == 73 and record[0] == 3)):
                    link["bad_fields"] += 1
                    return
                node = struct.unpack_from(">H", record, 1)[0]
                if not admission.matches(node, mac):
                    if bridge_key is not None:
                        hold_join(node, mac, "Identity not in roster", "Gateway")
                    return
                if join_identity(node, mac) in registry["pending_joins"]:
                    return
                admission.set_blocked(registry["blocked"])
                def failed(identity):
                    record_failed_proof(identity)
                    hold_join(identity, mac, "Join proof rejected", "Gateway")
                    admission.cancel_challenge(identity)
                response = admission.handle(mac, record, failed if bridge_key is not None else None)
                if response is not None:
                    reply = mac + response
                    send_record(T_ADMISSION_TX, reply if bridge_key is None else reply + bridge_tag(b"admission", reply))
                    opcode = response[0]
                    node_id = struct.unpack_from(">H", response, 1)[0]
                    if opcode == 2:
                        add_event("INFO", f"Admission challenge sent to node {node_id}.")
                    elif opcode == 4:
                        add_event("INFO", f"Node {node_id} admitted by H01; awaiting telemetry.")
        return
    domains = {T_VERIFIED_TELEMETRY: b"telemetry", T_VERIFIED_HISTORY: b"history",
               T_VERIFIED_STATUS: b"status", T_VERIFIED_RESULT: b"result"}
    if rtype in domains:
        payload, tag = payload[:-32], payload[-32:]
        if bridge_key is None or not hmac.compare_digest(tag, bridge_tag(domains[rtype], payload)):
            link["bridge_auth_dropped"] += 1
            return
        if rtype == T_VERIFIED_HISTORY:
            try:
                if queue_history(payload):
                    record_packet("History", len(encoded) + 1, struct.unpack_from(">H", payload)[0])
            except (ValueError, struct.error):
                link["bad_fields"] += 1
            return
    decoder = DECODERS.get(rtype)
    msg = None
    if decoder is not None:
        try:
            reader = Reader(payload)
            msg = decoder(reader)
            reader.end()
            if rtype == T_VERIFIED_STATUS:
                msg["verified"] = True
        except (ValueError, struct.error) as exc:
            link["bad_fields"] += 1
            logger.warning(f"Malformed gateway record 0x{rtype:02x}: {exc}")
            return
    handler = HANDLERS.get(msg.get("t")) if msg else None
    with lock:
        gateway["last_seen"] = time.monotonic()
        if not gateway["online"]:
            gateway["online"] = True
            add_event("INFO", "Gateway ESP link is up (UART D0/D1).")
            send_policy()
            send_scan_request()
        if handler is None:
            link["unknown_type"] += 1
            return
        try:
            accepted = handler(msg)
            if rtype == T_VERIFIED_TELEMETRY and accepted:
                kind = {1: "Sensor", 2: "Room state", 3: "Heartbeat"}[msg["kind"]]
                record_packet(kind, len(encoded) + 1, msg["node"], sequence=msg["seq"])
            elif rtype == T_VERIFIED_STATUS:
                record_packet("Status", len(encoded) + 1)
            elif rtype == T_VERIFIED_RESULT and accepted:
                record_packet("Result", len(encoded) + 1)
        except (KeyError, TypeError, ValueError) as exc:
            link["bad_fields"] += 1
            logger.warning(f"Rejected gateway record {msg.get('t')!r}: {exc}")


# ---- field validation helpers ----
def _int(msg, key, lo, hi, default=None):
    value = msg.get(key, default)
    if isinstance(value, bool) or not isinstance(value, int) or not lo <= value <= hi:
        raise ValueError(f"{key} missing or out of range")
    return value


def _text(msg, key, maxlen, default=""):
    value = msg.get(key, default)
    if value is None:
        value = default
    if not isinstance(value, str):
        raise ValueError(f"{key} must be text")
    return value.strip()[:maxlen]


def _u64_text(msg, key, default="0"):
    value = msg.get(key, default)
    if isinstance(value, bool):
        raise ValueError(f"{key} invalid")
    number = int(value)          # accepts int or decimal string
    if not 0 <= number <= U64_MAX:
        raise ValueError(f"{key} out of range")
    return str(number)


def _node_record(node_id):
    node = nodes.get(node_id)
    if node is None:
        node = {
            "node_id": node_id, "boot": "0", "rev": 0, "room_hint": "", "fw": "",
            "last_seen": None, "rssi": None, "resources": {}, "was_online": False,
        }
        nodes[node_id] = node
    return node


def _accept_node_message(msg):
    """Common checks for node records. Returns the node record or None if blocked."""
    node_id = _int(msg, "node", 0, 65535)
    if bridge_key is not None and node_id in ROOM_IDS and msg["t"] != "telemetry":
        link["bridge_auth_dropped"] += 1
        return None
    if node_id in registry["blocked"]:
        link["blocked_dropped"] += 1
        return None
    node = _node_record(node_id)
    first_time = node["last_seen"] is None
    node["last_seen"] = time.monotonic()
    if first_time:
        registered = str(node_id) in registry["nodes"]
        if registered or AUTO_ADD_VERIFIED_NODES:
            add_event("INFO", f"Node {node_id} verified by the gateway; showing its room.")
        else:
            add_event("WARN", f"Node {node_id} verified by the gateway but not registered; use ADD ESP-NOW NODE to show it.")
    return node


def _resource_record(node, res_num):
    res = node["resources"].get(res_num)
    if res is None:
        res = {
            "num": res_num, "kind": "unknown", "label": f"Resource {res_num}", "unit": "",
            "scale": 1, "min": None, "max": None, "writable": False, "provider_id": node["node_id"],
            "value": None, "quality": "UNSYNCED", "state_version": 0, "updated": None,
        }
        node["resources"][res_num] = res
    return res


# ---- uplink handlers (gateway -> UNO Q) ----
def h_hello(msg):
    gateway["fw"] = _text(msg, "fw", 40)
    gateway["boot"] = _u64_text(msg, "boot")
    add_event("INFO", f"Gateway started ({gateway['fw'] or 'unknown firmware'}, boot {gateway['boot']}).")
    send_policy()
    send_scan_request()


def h_gw(msg):
    gateway["uptime_ms"] = _int(msg, "up", 0, U64_MAX, 0)
    if "fw" in msg:
        gateway["fw"] = _text(msg, "fw", 40)
    if "boot" in msg:
        gateway["boot"] = _u64_text(msg, "boot")
    gateway["security_ready"] = bool(msg.get("sec"))
    gateway["selftest"] = bool(msg.get("st"))
    gateway["stats"] = {k: msg[k] for k in ("rx", "ok", "rej", "con", "qd", "le") if isinstance(msg.get(k), int)}
    if msg.get("verified") and msg["boot"]:
        previous = gateway["verified_clock"]
        if (previous is None or msg["boot"] > previous[0] or
                (msg["boot"] == previous[0] and 0 < (msg["up"] - previous[1]) % 2**32 < 2**31)):
            gateway["verified_clock"] = (msg["boot"], msg["up"], time.monotonic(), msg["sec"])


def h_node(msg):
    node = _accept_node_message(msg)
    if node is None:
        return
    boot = _u64_text(msg, "boot")
    if node["boot"] != "0" and boot != node["boot"]:
        add_event("INFO", f"Node {node['node_id']} restarted (boot {node['boot']} -> {boot}); waiting for fresh values.")
        for res in node["resources"].values():
            res.update(value=None, quality="UNSYNCED", state_version=0, updated=None)
    node["boot"] = boot
    node["rev"] = _int(msg, "rev", 0, 2**32 - 1, 0)
    node["room_hint"] = _text(msg, "room", LABEL_MAX)
    node["fw"] = _text(msg, "fw", 40)


def h_res(msg):
    node = _accept_node_message(msg)
    if node is None:
        return
    res = _resource_record(node, _int(msg, "res", 0, 65535))
    kind = _text(msg, "kind", 24, "unknown").lower() or "unknown"
    scale = _int(msg, "scale", 1, 1_000_000, 1)
    lo = msg.get("min")
    hi = msg.get("max")
    lo = lo if isinstance(lo, int) and not isinstance(lo, bool) else None
    hi = hi if isinstance(hi, int) and not isinstance(hi, bool) else None
    # Writable only for kinds with a known control schema and a valid range
    # (contract: descriptors cannot grant arbitrary write controls).
    writable = (_text(msg, "access", 4, "R").upper() == "RW" and kind in WRITABLE_KINDS
                and lo is not None and hi is not None and lo < hi)
    res.update(
        kind=kind,
        label=_text(msg, "label", LABEL_MAX) or res["label"],
        unit=_text(msg, "unit", 12),
        scale=scale, min=lo, max=hi, writable=writable,
        provider_id=_int(msg, "prov", 0, 65535, node["node_id"]),
    )


def h_val(msg):
    node = _accept_node_message(msg)
    if node is None:
        return
    res = _resource_record(node, _int(msg, "res", 0, 65535))
    value = msg.get("v")
    if isinstance(value, bool):
        value = int(value)
    if value is not None and not isinstance(value, int):
        raise ValueError("v must be an integer (scaled) or null")
    quality = _text(msg, "q", 10, "VALID").upper()
    if quality not in QUALITIES:
        raise ValueError("unknown quality")
    res.update(value=value, quality=quality, state_version=_int(msg, "sv", 0, 2**32 - 1, res["state_version"]),
               updated=time.monotonic())


def h_hb(msg):
    node = _accept_node_message(msg)
    if node is None:
        return
    if "boot" in msg:
        boot = _u64_text(msg, "boot")
        if node["boot"] == "0":
            node["boot"] = boot
    rssi = msg.get("rssi")
    node["rssi"] = rssi if isinstance(rssi, int) and not isinstance(rssi, bool) else None


def h_telemetry(msg):
    identity = msg["node"]
    if not production_node_allowed(identity):
        link["blocked_dropped"] += 1
        return
    cursor = (msg["boot"], msg["seq"])
    if cursor <= last_telemetry.get(identity, (0, 0)):
        link["telemetry_replayed"] += 1
        return
    node = _accept_node_message(msg)
    if node is None:
        return
    last_telemetry[identity] = cursor
    boot = str(msg["boot"])
    if node["boot"] != boot:
        for resource in node["resources"].values():
            resource.update(value=None, quality="UNSYNCED", state_version=0, updated=None)
        node.update(
            boot=boot,
            rev=1,
            room_hint={
                257: "Room A",
                258: "Room B",
                259: "Environment",
                260: "Node 4 (Water & Light)",
                261: "Node 5 (Temp & CO2)",
            }[identity],
        )
    if msg["kind"] == 3:
        return True
    if msg["kind"] == 1:
        if identity == 259:
            temperature, humidity, soil = msg["values"]
            readings = [(1, "temperature", "Temperature", "°C", 100, temperature, msg["seq"]),
                        (3, "soil", "Soil ADC", "", 1, soil, msg["seq"])]
            if humidity is not None or 2 in node["resources"]:
                readings.append((2, "humidity", "Relative humidity", "%", 100, humidity, msg["seq"]))
        elif identity == 260:
            water_level, light_lx = msg["values"]
            readings = [(1, "water_level", "Water level", "%", 100, water_level, msg["seq"]),
                        (2, "illuminance", "Ambient light", "lx", 1, light_lx, msg["seq"])]
        elif identity == 261:
            temperature, co2_ppm = msg["values"]
            readings = [(1, "temperature", "Temperature", "°C", 100, temperature, msg["seq"]),
                        (2, "co2", "CO2", "ppm", 1, co2_ppm, msg["seq"])]
        else:
            readings = []
    else:
        light, window, light_version, window_version, window_ready = msg["values"]
        readings = [(1, "light", "Light", "%", 100, light, light_version),
                    (2, "cover", "Commanded window", "°", 1, window, window_version)]
    for number, kind, label, unit, scale, value, version in readings:
        binary = kind == "light"
        adjustable = kind == "cover" and window_ready
        limits = (0, 10000) if binary else (15, 75) if adjustable else (None, None)
        _resource_record(node, number).update(kind=kind, label=label, unit=unit, scale=scale,
                                              writable=binary or adjustable, binary=binary, min=limits[0],
                                              max=limits[1], value=value, state_version=version,
                                              quality="VALID" if value is not None else "INVALID",
                                              updated=node["last_seen"])
    return True


def h_rej(msg):
    node_id = msg.get("node")
    why = _text(msg, "why", 24, "REJECTED")
    mac = _text(msg, "mac", 17)
    key = (node_id, why)
    now = time.monotonic()
    if now - _reject_last.get(key, 0) < 10:
        return                      # rate-limit identical terminal messages
    _reject_last[key] = now
    who = f"node {node_id}" if isinstance(node_id, int) else f"unknown sender {mac or ''}".strip()
    add_event("WARN", f"Security check rejected a frame from {who}: {why}.")


def h_result(msg):
    cmd_id = _text(msg, "cmd", 32).lower()
    status = _text(msg, "st", 20).upper()
    if status not in STATUSES:
        raise ValueError("unknown status")
    cmd = commands.get(cmd_id)
    if cmd is None:
        return
    if cmd.get("verified"):
        if msg.get("verified_node") != cmd["node_id"] or msg.get("verified_boot") != cmd["semantic"][3]:
            return
    elif "verified_node" in msg:
        return
    if cmd["status"] not in ("QUEUED",):
        return                      # final state already recorded
    cmd["updated"] = time.time()
    if status == "QUEUED":
        cmd["detail"] = "handed to the radio by the gateway"
        return True
    cmd["status"] = status
    cmd["detail"] = _text(msg, "detail", 80)
    if status in ("APPLIED", "OK"):
        applied = msg.get("v")
        sv = msg.get("sv")
        cmd["applied_value"] = applied if isinstance(applied, int) else None
        cmd["state_version"] = sv if isinstance(sv, int) else None
        node = nodes.get(cmd["node_id"])
        if (node is not None and cmd["res"] in node["resources"] and
                (not cmd.get("verified") or (node["boot"] == msg["verified_boot"] and
                                             sv >= node["resources"][cmd["res"]]["state_version"]))):
            res = node["resources"][cmd["res"]]
            if isinstance(applied, int):
                res["value"] = applied
                res["quality"] = "VALID"
                res["updated"] = time.monotonic()
            if isinstance(sv, int):
                res["state_version"] = sv
    level = "INFO" if status in ("APPLIED", "OK") else "WARN"
    add_event(level, f"Command {cmd_id[:8]} on {cmd['resource_id']}: {status}.")
    return True


def h_log(msg):
    level = _text(msg, "lvl", 8, "INFO").upper()
    if level not in ("INFO", "WARN", "ERROR"):
        level = "INFO"
    add_event(level, f"Gateway: {_text(msg, 'msg', 160)}")


HANDLERS = {
    "hello": h_hello, "gw": h_gw, "node": h_node, "res": h_res, "val": h_val,
    "hb": h_hb, "rej": h_rej, "result": h_result, "log": h_log, "telemetry": h_telemetry,
}

# --------------------------------------------------------------------------
# Views for the API
# --------------------------------------------------------------------------
def _gateway_online():
    seen = gateway["last_seen"]
    return seen is not None and time.monotonic() - seen < GATEWAY_OFFLINE_S


def _node_online(node):
    if node is None or node["last_seen"] is None or not _gateway_online():
        return False
    limit = PRODUCTION_OFFLINE_S if node["node_id"] in last_telemetry else NODE_OFFLINE_S
    return time.monotonic() - node["last_seen"] < limit


def _resource_view(node, res):
    now = time.monotonic()
    quality = res["quality"]
    age_ms = None
    if res["updated"] is not None:
        age_ms = int((now - res["updated"]) * 1000)
        if quality == "VALID" and (age_ms > RESOURCE_STALE_S * 1000 or not _node_online(node)):
            quality = "STALE"
    view = {
        "resource_id": f"n{node['node_id']}-r{res['num']}",
        "resource_num": (node["node_id"] << 16) | res["num"],
        "node_id": node["node_id"],
        "provider_id": res["provider_id"],
        "kind": res["kind"],
        "label": res["label"],
        "unit": res["unit"],
        "scale": res["scale"],
        "access": "RW" if res["writable"] else "R",
        "actions": ["SET"] if res["writable"] else [],
        "value": res["value"],
        "quality": quality,
        "age_ms": age_ms,
        "owner_boot_id": node["boot"],
        "state_version": res["state_version"],
    }
    if res["min"] is not None:
        view["min"] = res["min"]
    if res["max"] is not None:
        view["max"] = res["max"]
    if res.get("binary"):
        view["step"] = res["max"] - res["min"]
    return view


def _visible_node_ids():
    ids = set()
    for key in registry["nodes"]:
        ids.add(int(key))
    if AUTO_ADD_VERIFIED_NODES:
        ids.update(nid for nid, n in nodes.items() if n["last_seen"] is not None)
    return sorted(n for n in ids if n not in registry["blocked"])


def _room_view(node_id):
    node = nodes.get(node_id)
    reg = registry["nodes"].get(str(node_id), {})
    label = reg.get("label") or (node["room_hint"] if node else "") or f"Node {node_id}"
    view = {
        "room_id": reg.get("room_id") or f"room_{node_id}",
        "node_id": node_id,
        "label": label,
        "status": "online" if _node_online(node) else "offline",
        "transport": "esp-now",
        "registered": bool(reg),
        "boot_id": node["boot"] if node else None,
        "descriptor_revision": node["rev"] if node else None,
        "last_seen_age_ms": int((time.monotonic() - node["last_seen"]) * 1000) if node and node["last_seen"] else None,
        "rssi": node["rssi"] if node else None,
        "resources": [_resource_view(node, r) for _, r in sorted(node["resources"].items())] if node else [],
    }
    if node_id in last_telemetry:
        view["authenticated_relay"] = True
        view["connection"] = view["status"]
        if view["status"] == "online" and view["last_seen_age_ms"] >= PRODUCTION_SUSPECT_S * 1000:
            view["connection"] = "suspect"
    return view


def _find_resource(resource_id):
    match = RES_ID_RE.match(resource_id or "")
    if not match:
        return None, None
    node_id, res_num = int(match.group(1)), int(match.group(2))
    node = nodes.get(node_id)
    if node is None or node_id in registry["blocked"] or res_num not in node["resources"]:
        return None, None
    return node, node["resources"][res_num]


def _error(status, message):
    return JSONResponse({"error": message}, status_code=status)


# --------------------------------------------------------------------------
# HTTP API (/api/v1)
# --------------------------------------------------------------------------
ui = WebUI()


def api_health():
    with lock:
        online = _gateway_online()
        seen = gateway["last_seen"]
        return {
            "role": "primary",
            "ready": online,
            "api_version": "v1",
            "field_path": "esp-now -> gateway ESP32-C6 -> UART D0/D1 -> UNO Q",
            "uptime_s": int(time.monotonic() - started_mono),
            "registry_revision": registry["revision"],
            "gateway": {
                "online": online,
                "age_ms": int((time.monotonic() - seen) * 1000) if seen else None,
                "firmware": gateway["fw"],
                "boot_id": gateway["boot"],
                "uptime_ms": gateway["uptime_ms"],
                "security_ready": gateway["security_ready"],
                "selftest": gateway["selftest"],
                "radio": gateway["stats"],
            },
            "provisioned_nodes": sorted(n for n in ROOM_IDS if admission is not None and admission.provisioned(n)),
            "missing_nodes": _missing_provisioned_nodes(),
            "pending_joins": [dict(item) for item in registry["pending_joins"].values()],
            "link": dict(link),
        }


def api_rooms():
    with lock:
        return {"registry_revision": registry["revision"], "rooms": [_room_view(n) for n in _visible_node_ids()]}


def api_snapshot():
    # Capture both views under one lock so a UART update cannot split the response.
    with lock:
        return {"health": api_health(), **api_rooms()}


def api_resources(room_id: str = ""):
    with lock:
        rooms = [_room_view(n) for n in _visible_node_ids()]
    if not room_id:
        return {"resources": [r for room in rooms for r in room["resources"]], "next_cursor": None}
    for room in rooms:
        if room["room_id"] == room_id:
            return {"resources": room["resources"], "next_cursor": None}
    return _error(404, "unknown room_id")


def api_resource_state(resource_id: str):
    with lock:
        node, res = _find_resource(resource_id)
        if res is None:
            return _error(404, "unknown resource_id")
        view = _resource_view(node, res)
        return {k: view[k] for k in ("resource_id", "value", "quality", "age_ms", "owner_boot_id", "state_version")}


async def api_post_command(request: Request):
    try:
        body = await request.json()
    except ValueError:
        return _error(400, "body must be JSON")
    if not isinstance(body, dict):
        return _error(400, "body must be a JSON object")
    if len(json.dumps(body)) > 4096:
        return _error(413, "body too large")
    unknown = set(body) - COMMAND_FIELDS
    if unknown:
        return _error(400, f"unknown fields: {', '.join(sorted(unknown))}")
    cmd_id = str(body.get("command_id", "")).lower()
    if not CMD_ID_RE.match(cmd_id):
        return _error(400, "command_id must be 32 hex characters")
    action = str(body.get("action", "")).upper()
    value = body.get("value")
    if action not in ACTIONS:
        return _error(400, "unknown action")
    if isinstance(value, bool) or not isinstance(value, int) or not -2**31 <= value < 2**31:
        return _error(400, "value must be a 32-bit integer (already scaled)")
    try:
        ttl_ms = int(body.get("ttl_ms", MAX_TTL_MS))
        lease_ms = int(body.get("lease_ms", 0))
        expected_sv = int(body.get("expected_state_version"))
        expected_boot = str(int(body.get("expected_owner_boot_id")))
    except (TypeError, ValueError):
        return _error(400, "ttl_ms, lease_ms, expected_state_version and expected_owner_boot_id must be integers")
    if not 0 < ttl_ms <= MAX_TTL_MS:
        return _error(400, f"ttl_ms must be 1..{MAX_TTL_MS}")
    lease_ms = max(0, min(lease_ms, 2**32 - 1))

    with lock:
        semantic = (body.get("resource_id"), action, value, expected_boot, expected_sv)
        existing = commands.get(cmd_id)
        if existing is not None:
            if existing["semantic"] != semantic:
                return _error(409, "command_id reused with different content")
            return JSONResponse(_command_view(existing), status_code=202)
        node, res = _find_resource(body.get("resource_id"))
        if res is None:
            return _error(404, "unknown resource_id")
        if not res["writable"] or action != "SET":
            return _error(403, "action not allowed for this resource")
        if not res["min"] <= value <= res["max"]:
            return _error(400, f"value outside {res['min']}..{res['max']}")
        if res.get("binary") and (value not in (0, 10000) or lease_ms):
            return _error(400, "light requires 0 or 10000 with no lease")
        if res["kind"] == "cover" and lease_ms:
            return _error(400, "Window override duration is managed by the room")
        if expected_boot != node["boot"] or expected_sv != res["state_version"]:
            return _error(409, "stale: owner boot or state version changed; refresh and retry")
        if not _gateway_online():
            return _error(503, "gateway ESP is offline")
        if not _node_online(node):
            return _error(503, "room node is offline")
        now = time.monotonic()
        bridge_deadline = None
        if res.get("binary") or res["kind"] == "cover":
            clock = gateway["verified_clock"]
            if bridge_key is None or clock is None or not clock[3] or now - clock[2] >= GATEWAY_OFFLINE_S:
                return _error(503, "authenticated gateway is offline")
            bridge_deadline = (clock[0], (clock[1] + int((now - clock[2]) * 1000) + ttl_ms) & 0xFFFFFFFF)
        cmd = {
            "command_id": cmd_id, "resource_id": body["resource_id"], "node_id": node["node_id"],
            "res": res["num"], "action": action, "value": value, "semantic": semantic,
            "status": "QUEUED", "detail": "sent to gateway", "applied_value": None, "state_version": None,
            "created": time.time(), "updated": time.time(),
            "deadline": now + ttl_ms / 1000.0 + COMMAND_GRACE_S,
            "verified": bridge_deadline is not None,
        }
        commands[cmd_id] = cmd
        _prune_commands()
    sent = send_command_record(cmd_id, cmd["node_id"], cmd["res"], action, value,
                               expected_boot, expected_sv, lease_ms, ttl_ms, bridge_deadline)
    if not sent:
        with lock:
            cmd.update(status="BUSY", detail="UART queue full", updated=time.time())
        return _error(503, "gateway link busy")
    add_event("INFO", f"Command {cmd_id[:8]} queued: {body['resource_id']} SET {value}.")
    return JSONResponse({"backend": "unoq", **_command_view(cmd)}, status_code=202)


def _command_view(cmd):
    return {
        "command_id": cmd["command_id"], "resource_id": cmd["resource_id"], "status": cmd["status"],
        "detail": cmd["detail"], "applied_value": cmd["applied_value"], "state_version": cmd["state_version"],
        "created_at": cmd["created"], "updated_at": cmd["updated"],
    }


def _prune_commands():
    if len(commands) <= 200:
        return
    for cmd_id, _ in sorted(commands.items(), key=lambda kv: kv[1]["created"])[: len(commands) - 200]:
        del commands[cmd_id]


def api_get_command(command_id: str):
    with lock:
        cmd = commands.get(command_id.lower())
        if cmd is None:
            return _error(404, "unknown command_id")
        return _command_view(cmd)


async def api_review_join(request: Request):
    # Separate from room registration. A retry cannot change keys or lift a policy block.
    if request.headers.get("content-type", "").split(";")[0].strip() != "application/json":
        return _error(415, "Expected JSON")
    try:
        body = await request.json()
    except ValueError:
        return _error(400, "Invalid review")
    if not isinstance(body, dict) or body.get("approve") is not True:
        return _error(400, "Explicit approval required")
    with lock:
        pending = registry["pending_joins"]
        identity = next((k for k, v in pending.items() if v["review"] == body.get("review")), None)
        if identity is None:
            return _error(409, "This request is no longer pending")
        item = pending.pop(identity)
        if not save_registry():
            pending[identity] = item
            return _error(503, "Could not save approval")
        node = item["node"]
        if admission and admission.matches(node, bytes.fromhex(item["mac"].replace(":", ""))):
            admission.cancel_challenge(node)
        add_event("INFO", f"Operator approved a fresh authentication attempt for claimed node {node}.")
    send_scan_request()
    return {"retry_approved": True}


async def api_approve(node_id: int, request: Request):
    if not 0 <= node_id <= 65535:
        return _error(400, "node_id must be 0..65535")
    try:
        body = await request.json()
    except ValueError:
        body = {}
    body = body if isinstance(body, dict) else {}
    label = str(body.get("label") or "").strip()[:LABEL_MAX]
    if not label:
        return _error(400, "label is required")
    room_id = str(body.get("room_id") or f"room_{node_id}")[:40]
    with lock:
        registry["nodes"][str(node_id)] = {"label": label, "room_id": room_id, "transport": "esp-now"}
        cleared = registry["strikes"].pop(str(node_id), None)
        if node_id in registry["blocked"]:
            registry["blocked"].remove(node_id)
        registry["revision"] += 1
        save_registry()
    send_policy()
    if cleared:
        add_event("INFO", f"Operator cleared {cleared['count']} admission strikes for node {node_id}.")
    add_event("INFO", f"Node {node_id} registered as '{label}'. Data appears once the gateway verifies it.")
    return {"node_id": node_id, "room_id": room_id, "label": label, "registry_revision": registry["revision"]}


def api_revoke(node_id: int):
    if not 0 <= node_id <= 65535:
        return _error(400, "node_id must be 0..65535")
    with lock:
        registry["nodes"].pop(str(node_id), None)
        if node_id not in registry["blocked"]:
            registry["blocked"].append(node_id)
        if admission is not None:
            admission.set_blocked(registry["blocked"])
        nodes.pop(node_id, None)
        registry["revision"] += 1
        save_registry()
    send_policy()
    add_event("INFO", f"Node {node_id} removed; the gateway now drops its records. Re-add it with ADD ESP-NOW NODE.")
    return {"node_id": node_id, "revoked": True, "registry_revision": registry["revision"]}


def api_gateway_log(since: int = 0):
    with lock:
        items = [e for e in events if e["seq"] > since]
        if since == 0:
            items = items[-50:]
        return {"next": event_seq, "events": items}


async def api_selftest(request: Request):
    try:
        body = await request.json()
    except ValueError:
        body = {}
    on = bool(body.get("on")) if isinstance(body, dict) else False
    if not _gateway_online():
        return _error(503, "gateway ESP is offline")
    send_selftest(on)
    add_event("INFO", f"Self-test {'enable' if on else 'disable'} request sent to the gateway.")
    return {"selftest_requested": on}


def api_scan():
    if not _gateway_online():
        return _error(503, "gateway ESP is offline")
    send_policy()
    send_scan_request()
    missing = _missing_provisioned_nodes()
    add_event("INFO", "Manual scan for new nodes sent to the gateway.")
    return {"scan_requested": True, "missing_nodes": missing}


ui.expose_api("GET", "/api/v1/health", api_health)
ui.expose_api("GET", "/api/v1/rooms", api_rooms)
ui.expose_api("GET", "/api/v1/snapshot", api_snapshot)
ui.expose_api("GET", "/api/v1/packets", api_packets)
ui.expose_api("GET", "/api/v1/resources", api_resources)
ui.expose_api("GET", "/api/v1/resources/{resource_id}/state", api_resource_state)
ui.expose_api("POST", "/api/v1/commands", api_post_command)
ui.expose_api("GET", "/api/v1/commands/{command_id}", api_get_command)
ui.expose_api("POST", "/api/v1/admin/nodes/{node_id}/approve", api_approve)
ui.expose_api("POST", "/api/v1/admin/joins/approve", api_review_join)
ui.expose_api("POST", "/api/v1/admin/nodes/{node_id}/revoke", api_revoke)
ui.expose_api("POST", "/api/v1/admin/scan", api_scan)
ui.expose_api("GET", "/api/v1/gateway/log", api_gateway_log)
ui.expose_api("POST", "/api/v1/gateway/selftest", api_selftest)

# --------------------------------------------------------------------------
# Housekeeping loop
# --------------------------------------------------------------------------
def housekeeping():
    time.sleep(1)
    with lock:
        now = time.monotonic()
        online = _gateway_online()
        if gateway["online"] and not online:
            gateway["online"] = False
            add_event("ERROR", "Gateway ESP link lost: no data on UART D0/D1. Check wiring, power and gateway firmware.")
        for node in nodes.values():
            node_online = _node_online(node)
            if node["was_online"] and not node_online and online:
                add_event("WARN", f"Node {node['node_id']} went offline.")
            node["was_online"] = node_online
        for cmd in commands.values():
            if cmd["status"] == "QUEUED" and now > cmd["deadline"]:
                cmd.update(status="UNKNOWN", detail="no result from the room node before the deadline", updated=time.time())
                add_event("WARN", f"Command {cmd['command_id'][:8]} on {cmd['resource_id']}: no result (UNKNOWN).")
    if online:
        now_mono = time.monotonic()
        policy_interval = POLICY_RESEND_S if gateway["security_ready"] else POLICY_FAST_RESEND_S
        if now_mono - _last_policy_sent >= policy_interval:
            send_policy()
        if _missing_provisioned_nodes() and now_mono - _last_scan_sent >= SCAN_INTERVAL_S:
            send_scan_request()


load_registry()
Bridge.provide("gw_rx", on_gw_rx)
threading.Thread(target=tx_worker, name="gateway-tx", daemon=True).start()
if bridge_key is not None:
    threading.Thread(target=history_worker, name="bridge-history", daemon=True).start()
    send_policy()
add_event("INFO", f"UNO Q API started; registry stored in {REGISTRY_FILE}.")

App.run(user_loop=housekeeping)

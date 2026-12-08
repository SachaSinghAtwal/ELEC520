"""AETHER Room Dashboard - UNO Q Linux side (Arduino App Lab entry point).

What this file does
-------------------
* Serves the dashboard page (assets/index.html) on port 7000 via the WebUI Brick.
* Serves the project /api/v1 API that the dashboard uses (same origin, same port).
* Talks to the gateway ESP32-C6 over the UNO Q's D0/D1 UART. The UNO Q
  microcontroller (sketch/sketch.ino) is only a byte pipe: it forwards UART
  bytes to Python as hex with Bridge.notify("gw_rx", hex) and writes what
  Python sends with Bridge.call("gw_tx", hex).

UART framing is Member 1's M15 serial_link format (COMMS/components/serial_link,
home::serial): COBS frames ended by 0x00; decoded envelope (big-endian)
version u8=1 | type u8 | length u16 | seq u32 | payload <= 256 | CRC32C u32.
Record payloads are explicit big-endian fields; the type codes and layouts
below must match components/unoq_link/src/unoq_link.cpp. Both are documented
in the repository README ("UART record reference").

Trust boundary: the gateway ESP verifies every radio frame (teammates' security
module) BEFORE it sends anything here. This file never sees radio frames or
keys; it only receives records the gateway has already accepted.
"""

import json
import os
import queue
import re
import struct
import threading
import time
from collections import deque

from fastapi import Request
from fastapi.responses import JSONResponse

from arduino.app_utils import App, Bridge, Logger
from arduino.app_bricks.web_ui import WebUI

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
RESOURCE_STALE_S = 60.0     # a value older than this is reported as STALE
POLICY_RESEND_S = 10.0      # how often the blocked-node list is re-sent to the gateway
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

# --------------------------------------------------------------------------
# State (all guarded by `lock`)
# --------------------------------------------------------------------------
lock = threading.RLock()
started_mono = time.monotonic()

registry = {"revision": 0, "nodes": {}, "blocked": []}   # persisted
nodes = {}            # node_id -> live node record (not persisted)
commands = {}         # command_id -> command record
events = deque(maxlen=300)
event_seq = 0
gateway = {
    "last_seen": None, "online": False, "fw": "", "boot": "", "uptime_ms": 0,
    "security_ready": None, "selftest": False, "stats": {},
}
link = {
    "frames_ok": 0, "cobs_errors": 0, "bad_length": 0, "bad_version": 0, "crc_errors": 0,
    "seq_gaps": 0, "bad_fields": 0, "unknown_type": 0, "overflow": 0, "bad_hex": 0,
    "blocked_dropped": 0, "tx_frames": 0, "tx_errors": 0, "tx_drops": 0,
}
_last_policy_sent = 0.0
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
                "blocked": [int(n) for n in data.get("blocked", []) if 0 <= int(n) <= 65535],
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
        os.replace(tmp, REGISTRY_FILE)
    except OSError as exc:
        logger.warning(f"Could not save registry: {exc}")


# --------------------------------------------------------------------------
# UART link: UNO Q -> gateway
# --------------------------------------------------------------------------
# ---- M15 serial_link framing (must match components/serial_link) ----
LINK_VERSION = 1
MAX_PAYLOAD = 256

# Record types (envelope `type`); must match components/unoq_link. Type 0x01 is
# reserved by COMMS home::serial::wrapSealed for forwarded sealed frames.
T_SEALED_FRAME = 0x01
T_HELLO, T_GW_STATUS = 0x20, 0x21
T_NODE_INFO, T_RESOURCE, T_VALUE, T_HEARTBEAT = 0x30, 0x31, 0x32, 0x33
T_COMMAND_RESULT, T_REJECT, T_LOG = 0x34, 0x35, 0x36
T_POLICY, T_COMMAND, T_SELFTEST = 0xA0, 0xA1, 0xA2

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


def d_reject(r):
    has, node = r.take(">BH")
    mac = ":".join(f"{b:02x}" for b in r.raw(6))
    return {"t": "rej", "node": node if has else None, "mac": mac, "why": r.str8()}


def d_log(r):
    level = r.take(">B")
    return {"t": "log", "lvl": LOG_LEVELS[level] if level < len(LOG_LEVELS) else "INFO", "msg": r.str8()}


DECODERS = {
    T_HELLO: d_hello, T_GW_STATUS: d_gw_status, T_NODE_INFO: d_node, T_RESOURCE: d_resource,
    T_VALUE: d_value, T_HEARTBEAT: d_heartbeat, T_COMMAND_RESULT: d_result, T_REJECT: d_reject,
    T_LOG: d_log,
}

# --------------------------------------------------------------------------
# UART link: UNO Q -> gateway
# --------------------------------------------------------------------------
tx_queue = queue.Queue(maxsize=200)
_tx_seq = 0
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
        tx_queue.put_nowait(frame_envelope(rtype, payload).hex())
        return True
    except queue.Full:
        link["tx_drops"] += 1
        return False


def tx_worker():
    last_error_log = 0.0
    while True:
        hex_frame = tx_queue.get()
        try:
            for i in range(0, len(hex_frame), TX_CHUNK):
                Bridge.call("gw_tx", hex_frame[i:i + TX_CHUNK], timeout=3)
            link["tx_frames"] += 1
        except Exception as exc:  # Bridge errors are not typed
            link["tx_errors"] += 1
            if time.monotonic() - last_error_log > 30:
                last_error_log = time.monotonic()
                logger.warning(f"Could not write to the gateway UART via the MCU: {exc}")


def send_policy():
    global _last_policy_sent
    with lock:
        rev = registry["revision"] & 0xFFFFFFFF
        blocked = sorted(registry["blocked"])[:64]
    _last_policy_sent = time.monotonic()
    send_record(T_POLICY, struct.pack(">IB", rev, len(blocked)) + b"".join(struct.pack(">H", n) for n in blocked))


def send_command_record(cmd_id, node, res, action, value, boot, sv, lease, ttl):
    payload = bytes.fromhex(cmd_id) + struct.pack(
        ">HHHiQIII", node, res, ACTION_CODES[action], value, int(boot), sv, lease, ttl)
    return send_record(T_COMMAND, payload)


def send_selftest(on):
    return send_record(T_SELFTEST, bytes([1 if on else 0]))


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
    decoder = DECODERS.get(rtype)
    msg = None
    if decoder is not None:
        try:
            reader = Reader(dec[8:8 + length])
            msg = decoder(reader)
            reader.end()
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
        if handler is None:
            link["unknown_type"] += 1
            return
        try:
            handler(msg)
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


def h_gw(msg):
    gateway["uptime_ms"] = _int(msg, "up", 0, U64_MAX, 0)
    if "fw" in msg:
        gateway["fw"] = _text(msg, "fw", 40)
    if "boot" in msg:
        gateway["boot"] = _u64_text(msg, "boot")
    gateway["security_ready"] = bool(msg.get("sec"))
    gateway["selftest"] = bool(msg.get("st"))
    gateway["stats"] = {k: msg[k] for k in ("rx", "ok", "rej", "con", "qd", "le") if isinstance(msg.get(k), int)}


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
    if cmd["status"] not in ("QUEUED",):
        return                      # final state already recorded
    cmd["updated"] = time.time()
    if status == "QUEUED":
        cmd["detail"] = "handed to the radio by the gateway"
        return
    cmd["status"] = status
    cmd["detail"] = _text(msg, "detail", 80)
    if status in ("APPLIED", "OK"):
        applied = msg.get("v")
        sv = msg.get("sv")
        cmd["applied_value"] = applied if isinstance(applied, int) else None
        cmd["state_version"] = sv if isinstance(sv, int) else None
        node = nodes.get(cmd["node_id"])
        if node is not None and cmd["res"] in node["resources"]:
            res = node["resources"][cmd["res"]]
            if isinstance(applied, int):
                res["value"] = applied
                res["quality"] = "VALID"
                res["updated"] = time.monotonic()
            if isinstance(sv, int):
                res["state_version"] = sv
    level = "INFO" if status in ("APPLIED", "OK") else "WARN"
    add_event(level, f"Command {cmd_id[:8]} on {cmd['resource_id']}: {status}.")


def h_log(msg):
    level = _text(msg, "lvl", 8, "INFO").upper()
    if level not in ("INFO", "WARN", "ERROR"):
        level = "INFO"
    add_event(level, f"Gateway: {_text(msg, 'msg', 160)}")


HANDLERS = {
    "hello": h_hello, "gw": h_gw, "node": h_node, "res": h_res, "val": h_val,
    "hb": h_hb, "rej": h_rej, "result": h_result, "log": h_log,
}

# --------------------------------------------------------------------------
# Views for the API
# --------------------------------------------------------------------------
def _gateway_online():
    seen = gateway["last_seen"]
    return seen is not None and time.monotonic() - seen < GATEWAY_OFFLINE_S


def _node_online(node):
    return (node is not None and node["last_seen"] is not None and _gateway_online()
            and time.monotonic() - node["last_seen"] < NODE_OFFLINE_S)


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
            "link": dict(link),
        }


def api_rooms():
    with lock:
        return {"registry_revision": registry["revision"], "rooms": [_room_view(n) for n in _visible_node_ids()]}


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
        if expected_boot != node["boot"] or expected_sv != res["state_version"]:
            return _error(409, "stale: owner boot or state version changed; refresh and retry")
        if not _gateway_online():
            return _error(503, "gateway ESP is offline")
        if not _node_online(node):
            return _error(503, "room node is offline")
        now = time.monotonic()
        cmd = {
            "command_id": cmd_id, "resource_id": body["resource_id"], "node_id": node["node_id"],
            "res": res["num"], "action": action, "value": value, "semantic": semantic,
            "status": "QUEUED", "detail": "sent to gateway", "applied_value": None, "state_version": None,
            "created": time.time(), "updated": time.time(),
            "deadline": now + ttl_ms / 1000.0 + COMMAND_GRACE_S,
        }
        commands[cmd_id] = cmd
        _prune_commands()
    sent = send_command_record(cmd_id, cmd["node_id"], cmd["res"], action, value,
                               expected_boot, expected_sv, lease_ms, ttl_ms)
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
        if node_id in registry["blocked"]:
            registry["blocked"].remove(node_id)
        registry["revision"] += 1
        save_registry()
    send_policy()
    add_event("INFO", f"Node {node_id} registered as '{label}'. Data appears once the gateway verifies it.")
    return {"node_id": node_id, "room_id": room_id, "label": label, "registry_revision": registry["revision"]}


def api_revoke(node_id: int):
    if not 0 <= node_id <= 65535:
        return _error(400, "node_id must be 0..65535")
    with lock:
        registry["nodes"].pop(str(node_id), None)
        if node_id not in registry["blocked"]:
            registry["blocked"].append(node_id)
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


ui.expose_api("GET", "/api/v1/health", api_health)
ui.expose_api("GET", "/api/v1/rooms", api_rooms)
ui.expose_api("GET", "/api/v1/resources", api_resources)
ui.expose_api("GET", "/api/v1/resources/{resource_id}/state", api_resource_state)
ui.expose_api("POST", "/api/v1/commands", api_post_command)
ui.expose_api("GET", "/api/v1/commands/{command_id}", api_get_command)
ui.expose_api("POST", "/api/v1/admin/nodes/{node_id}/approve", api_approve)
ui.expose_api("POST", "/api/v1/admin/nodes/{node_id}/revoke", api_revoke)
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
                add_event("WARN", f"Node {node['node_id']} went offline (no verified data for {int(NODE_OFFLINE_S)} s).")
            node["was_online"] = node_online
        for cmd in commands.values():
            if cmd["status"] == "QUEUED" and now > cmd["deadline"]:
                cmd.update(status="UNKNOWN", detail="no result from the room node before the deadline", updated=time.time())
                add_event("WARN", f"Command {cmd['command_id'][:8]} on {cmd['resource_id']}: no result (UNKNOWN).")
    if online and time.monotonic() - _last_policy_sent > POLICY_RESEND_S:
        send_policy()


load_registry()
Bridge.provide("gw_rx", on_gw_rx)
threading.Thread(target=tx_worker, name="gateway-tx", daemon=True).start()
add_event("INFO", f"UNO Q API started; registry stored in {REGISTRY_FILE}.")

App.run(user_loop=housekeeping)

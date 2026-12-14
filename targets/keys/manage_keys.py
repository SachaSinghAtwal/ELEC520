#!/usr/bin/env python3
"""Generate and distribute ELEC520 production keys across all 7 devices.

Creates/updates `targets/keys/master_key_list.json` and writes least-privilege
`device_keys.h` files into each ESP32 target folder, H01's `admission_roster.json`
and `bridge_key.txt`, and `AetherDashboardApp_Final.zip`.
"""

import argparse
import hashlib
import json
from pathlib import Path
import secrets
import sys
import zipfile


KEYS_DIR = Path(__file__).resolve().parent
TARGETS_DIR = KEYS_DIR.parent
MASTER_FILE = KEYS_DIR / "master_key_list.json"
H01_DIR = TARGETS_DIR / "H01"
H01_APP_DIR = H01_DIR / "AetherDashboardApp"

DEFAULT_DEVICES = {
    "G01": {
        "node_id": 1,
        "folder": "G01",
        "mac": "b4:3a:45:8a:93:cc",
        "mac_verified": True,
    },
    "N01": {
        "node_id": 257,
        "folder": "N01",
        "mac": "d4:8c:49:56:e9:0c",
        "mac_verified": True,
    },
    "N02": {
        "node_id": 258,
        "folder": "N02",
        "mac": "02:52:00:00:01:02",
        "mac_verified": False,
    },
    "N03": {
        "node_id": 259,
        "folder": "N03",
        "mac": "98:a3:16:8f:ca:88",
        "mac_verified": True,
    },
    "N04": {
        "node_id": 260,
        "folder": "N04",
        "mac": "b4:3a:45:8a:a2:24",
        "mac_verified": True,
    },
    "N05": {
        "node_id": 261,
        "folder": "N05",
        "mac": "b4:3a:45:8a:8b:fc",
        "mac_verified": True,
    },
}

PAIR_LINKS = [
    ("1_257", "G01", "N01"),
    ("1_258", "G01", "N02"),
    ("1_259", "G01", "N03"),
    ("1_260", "G01", "N04"),
    ("1_261", "G01", "N05"),
    ("259_257", "N03", "N01"),
    ("259_258", "N03", "N02"),
    ("260_261", "N04", "N05"),
]


def random_nonzero_hex(num_bytes: int, forbidden: set[str]) -> str:
    while True:
        raw = secrets.token_bytes(num_bytes)
        if any(raw):
            hex_str = raw.hex()
            if hex_str not in forbidden:
                forbidden.add(hex_str)
                return hex_str


def normalize_mac(text: str) -> str:
    cleaned = text.strip().replace("-", ":").lower()
    if ":" not in cleaned and len(cleaned) == 12:
        cleaned = ":".join(cleaned[i:i + 2] for i in range(0, 12, 2))
    raw = bytes.fromhex(cleaned.replace(":", ""))
    if len(raw) != 6 or (raw[0] & 1) or not any(raw):
        raise ValueError(f"MAC {text!r} must be a 6-byte non-zero unicast address")
    return ":".join(f"{b:02x}" for b in raw)


def mac_to_hex12(mac: str) -> str:
    return mac.replace(":", "").lower()


def c_bytes(hex_str: str, indent: int = 4) -> str:
    raw = bytes.fromhex(hex_str)
    items = [f"0x{b:02X}" for b in raw]
    lines = []
    for i in range(0, len(items), 8):
        lines.append(" " * indent + ", ".join(items[i:i + 8]))
    return ",\n".join(lines)


def c_mac(mac: str) -> str:
    raw = bytes.fromhex(mac_to_hex12(mac))
    return "{ " + ", ".join(f"0x{b:02X}" for b in raw) + " }"


def compute_key_generation(master: dict) -> int:
    payload = {
        "pmk": master["pmk"],
        "bridge_key": master["bridge_key"],
        "pair_keys": dict(sorted(master["pair_keys"].items())),
        "devices": {
            name: {
                "node_id": dev["node_id"],
                "mac": dev["mac"],
                "join_key": dev.get("join_key", ""),
            }
            for name, dev in sorted(master["devices"].items())
        },
    }
    digest = hashlib.sha256(json.dumps(payload, sort_keys=True).encode("utf-8")).digest()
    gen = int.from_bytes(digest[:4], "big")
    return gen if gen != 0 else 1


def generate_master() -> dict:
    used_secrets: set[str] = set()
    devices = {}
    for name, meta in DEFAULT_DEVICES.items():
        entry = dict(meta)
        if entry["node_id"] >= 257:
            entry["join_key"] = random_nonzero_hex(32, used_secrets)
        devices[name] = entry

    pair_keys = {
        link_id: random_nonzero_hex(32, used_secrets)
        for link_id, _, _ in PAIR_LINKS
    }

    return {
        "version": 1,
        "pmk": random_nonzero_hex(16, used_secrets),
        "bridge_key": random_nonzero_hex(32, used_secrets),
        "devices": devices,
        "pair_keys": pair_keys,
    }


def validate_master(master: dict) -> None:
    macs = []
    for name, dev in master["devices"].items():
        norm = normalize_mac(dev["mac"])
        dev["mac"] = norm
        macs.append((name, norm))
    unique_macs = {m for _, m in macs}
    if len(unique_macs) != len(macs):
        raise ValueError("Duplicate MAC address in master_key_list.json")

    secrets_list = [master["pmk"], master["bridge_key"]]
    for dev in master["devices"].values():
        if "join_key" in dev:
            secrets_list.append(dev["join_key"])
    secrets_list.extend(master["pair_keys"].values())
    if len(set(secrets_list)) != len(secrets_list):
        raise ValueError("Duplicate cryptographic key detected in master_key_list.json")


def peers_for_device(master: dict, dev_name: str) -> list[tuple[str, int, str, str]]:
    devices = master["devices"]
    peers = []
    for link_id, left, right in PAIR_LINKS:
        if dev_name == left:
            other = right
        elif dev_name == right:
            other = left
        else:
            continue
        other_meta = devices[other]
        peers.append((other, other_meta["node_id"], other_meta["mac"], master["pair_keys"][link_id]))
    peers.sort(key=lambda item: item[1])
    return peers


def write_device_header(master: dict, dev_name: str) -> Path:
    dev = master["devices"][dev_name]
    out_path = TARGETS_DIR / DEFAULT_DEVICES[dev_name]["folder"] / "device_keys.h"
    out_path.parent.mkdir(parents=True, exist_ok=True)
    peers = peers_for_device(master, dev_name)

    gen = compute_key_generation(master)
    master["key_generation"] = f"0x{gen:08x}"

    lines = [
        "// Auto-generated by targets/keys/manage_keys.py.",
        "#pragma once",
        "",
        "#include <cstddef>",
        "#include <cstdint>",
        "",
        "namespace elec520::keys {",
        "",
        "struct PeerKeyEntry {",
        "    uint16_t node;",
        "    uint8_t mac[6];",
        "    uint8_t key[32];",
        "};",
        "",
        f"constexpr uint32_t kKeyGeneration = 0x{gen:08X}u;",
        f"constexpr uint16_t kDeviceNodeId = {dev['node_id']};",
        f'constexpr const char* kDeviceName = "{dev_name}";',
        f"constexpr bool kLocalMacVerified = {'true' if dev.get('mac_verified') else 'false'};",
        "",
        "constexpr uint8_t kNetworkPmk[16] = {",
        c_bytes(master["pmk"], 4),
        "};",
        "",
    ]

    if dev_name == "G01":
        lines.extend([
            "constexpr uint8_t kBridgeHostKey[32] = {",
            c_bytes(master["bridge_key"], 4),
            "};",
            "",
        ])
    else:
        lines.extend([
            "constexpr uint8_t kJoinKey[32] = {",
            c_bytes(dev["join_key"], 4),
            "};",
            "",
        ])

    lines.append(f"constexpr size_t kPeerCount = {len(peers)};")
    lines.append("constexpr PeerKeyEntry kPeers[kPeerCount] = {")
    for peer_name, peer_id, peer_mac, peer_key in peers:
        peer_verified = master["devices"][peer_name].get("mac_verified", False)
        note = "" if peer_verified else "  // placeholder MAC"
        lines.append("    {")
        lines.append(f"        {peer_id},  // {peer_name}{note}")
        lines.append(f"        {c_mac(peer_mac)},")
        lines.append("        {")
        lines.append(c_bytes(peer_key, 12))
        lines.append("        }")
        lines.append("    },")
    lines.extend([
        "};",
        "",
        "}  // namespace elec520::keys",
        "",
    ])

    out_path.write_text("\n".join(lines), encoding="utf-8")
    return out_path


def write_h01_outputs(master: dict) -> Path:
    roster = {}
    for name, dev in master["devices"].items():
        if dev["node_id"] >= 257:
            roster[str(dev["node_id"])] = {
                "mac": mac_to_hex12(dev["mac"]),
                "secret": dev["join_key"],
                "name": name,
                "mac_verified": bool(dev.get("mac_verified", False)),
            }

    roster_text = json.dumps(roster, indent=2) + "\n"
    bridge_text = master["bridge_key"] + "\n"

    for dir_path, roster_name, bridge_name in [
        (KEYS_DIR, "arduino_admission_roster.json", "arduino_bridge_key.txt"),
        (H01_DIR / "keys", "admission_roster.json", "bridge_key.txt"),
        (H01_APP_DIR / "keys", "admission_roster.json", "bridge_key.txt"),
    ]:
        dir_path.mkdir(parents=True, exist_ok=True)
        (dir_path / roster_name).write_text(roster_text, encoding="utf-8")
        (dir_path / bridge_name).write_text(bridge_text, encoding="utf-8")

    zip_path = H01_DIR / "AetherDashboardApp_Final.zip"
    with zipfile.ZipFile(zip_path, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        for file_path in sorted(H01_APP_DIR.rglob("*")):
            if not file_path.is_file():
                continue
            if "__pycache__" in file_path.parts or file_path.suffix == ".pyc":
                continue
            rel = file_path.relative_to(H01_APP_DIR).as_posix()
            zf.write(file_path, rel)
    return zip_path


def resolve_device_name(token: str) -> str:
    upper = token.strip().upper()
    if upper in DEFAULT_DEVICES:
        return upper
    for name, meta in DEFAULT_DEVICES.items():
        if str(meta["node_id"]) == upper:
            return name
    raise ValueError(f"Unknown device {token!r}; expected G01, N01..N05 or node ID")


def main() -> int:
    parser = argparse.ArgumentParser(description="Manage ELEC520 production device keys.")
    parser.add_argument(
        "--set-mac",
        action="append",
        default=[],
        metavar="DEV=MAC",
        help="Update a device MAC address (e.g. --set-mac N01=aa:bb:cc:dd:ee:ff)",
    )
    parser.add_argument(
        "--rotate-all",
        action="store_true",
        help="Regenerate all cryptographic keys while keeping existing MAC addresses",
    )
    args = parser.parse_args()

    if MASTER_FILE.exists() and not args.rotate_all:
        master = json.loads(MASTER_FILE.read_text(encoding="utf-8"))
        for name, meta in DEFAULT_DEVICES.items():
            if name in master.get("devices", {}):
                master["devices"][name]["folder"] = meta["folder"]
    else:
        old_macs = {}
        if MASTER_FILE.exists():
            old = json.loads(MASTER_FILE.read_text(encoding="utf-8"))
            old_macs = {
                k: (v["mac"], v.get("mac_verified", False))
                for k, v in old.get("devices", {}).items()
            }
        master = generate_master()
        for name, (mac, verified) in old_macs.items():
            if name in master["devices"]:
                master["devices"][name]["mac"] = mac
                master["devices"][name]["mac_verified"] = verified

    for item in args.set_mac:
        if "=" not in item:
            raise ValueError(f"Expected DEV=MAC, got {item!r}")
        dev_tok, mac_tok = item.split("=", 1)
        dev_name = resolve_device_name(dev_tok)
        master["devices"][dev_name]["mac"] = normalize_mac(mac_tok)
        master["devices"][dev_name]["mac_verified"] = True

    validate_master(master)
    master["key_generation"] = f"0x{compute_key_generation(master):08x}"
    MASTER_FILE.parent.mkdir(parents=True, exist_ok=True)
    MASTER_FILE.write_text(json.dumps(master, indent=2) + "\n", encoding="utf-8")

    headers = [write_device_header(master, name) for name in DEFAULT_DEVICES]
    zip_path = write_h01_outputs(master)

    print(f"Master key list saved: {MASTER_FILE}")
    for h in headers:
        print(f"Wrote key header: {h}")
    print(f"Wrote H01 bundle: {zip_path}")
    for name, dev in master["devices"].items():
        status = "VERIFIED" if dev.get("mac_verified") else "PLACEHOLDER"
        print(f"  {name:3s} (id={dev['node_id']:3d}) mac={dev['mac']} [{status}]")
    return 0


if __name__ == "__main__":
    sys.exit(main())

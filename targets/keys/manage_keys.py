#!/usr/bin/env python3
"""Prepare private firmware headers and an importable UNO Q bundle."""

import argparse
import hashlib
import json
from pathlib import Path
import secrets
import sys
import zipfile


KEYS_DIR = Path(__file__).resolve().parent
TARGETS_DIR = KEYS_DIR.parent
ROOT = TARGETS_DIR.parent
MASTER_FILE = ROOT / "secrets_local" / "master_key_list.json"
BUILD = ROOT / "build"
H01_DIR = TARGETS_DIR / "H01"
H01_APP_DIR = H01_DIR / "AetherDashboardApp"

DEFAULT_DEVICES = {
    "G01": {
        "node_id": 1,
        "mac": "b4:3a:45:8a:93:cc",
        "mac_verified": True,
    },
    "N01": {
        "node_id": 257,
        "mac": "d4:8c:49:56:e9:0c",
        "mac_verified": True,
    },
    "N02": {
        "node_id": 258,
        "mac": "02:52:00:00:01:02",
        "mac_verified": False,
    },
    "N03": {
        "node_id": 259,
        "mac": "98:a3:16:8f:ca:88",
        "mac_verified": True,
    },
    "N04": {
        "node_id": 260,
        "mac": "b4:3a:45:8a:a2:24",
        "mac_verified": True,
    },
    "N05": {
        "node_id": 261,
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
    if set(master["devices"]) != set(DEFAULT_DEVICES) or set(master["pair_keys"]) != {link[0] for link in PAIR_LINKS}:
        raise ValueError("Unexpected devices or links in master file")
    macs = []
    for name, dev in master["devices"].items():
        if dev["node_id"] != DEFAULT_DEVICES[name]["node_id"]:
            raise ValueError(f"Wrong node ID for {name}")
        norm = normalize_mac(dev["mac"])
        dev["mac"] = norm
        macs.append((name, norm))
    unique_macs = {m for _, m in macs}
    if len(unique_macs) != len(macs):
        raise ValueError("Duplicate MAC address in master_key_list.json")

    secrets_list = [master["pmk"], master["bridge_key"]]
    for dev in master["devices"].values():
        if dev["node_id"] != 1:
            secrets_list.append(dev["join_key"])
    secrets_list.extend(master["pair_keys"].values())
    raw = [bytes.fromhex(key) for key in secrets_list]
    if any(not any(key) or len(key) != (32 if i else 16) for i, key in enumerate(raw)):
        raise ValueError("Invalid key length or zero key")
    if len(set(raw)) != len(raw):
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
    out_path = BUILD / "keys" / dev_name / "device_keys.h"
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

    text = "\n".join(lines)
    if not out_path.exists() or out_path.read_text(encoding="utf-8") != text:
        out_path.write_text(text, encoding="utf-8")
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

    # Include only deployment files. Never package runtime databases or local backups.
    BUILD.mkdir(parents=True, exist_ok=True)
    zip_path = BUILD / "AetherDashboardApp_Final.zip"
    tmp = zip_path.with_suffix(".tmp")
    with zipfile.ZipFile(tmp, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        for pattern in ("app.yaml", "assets/*.js", "assets/*.html", "assets/*.css",
                        "python/*.py", "sketch/sketch.ino", "sketch/sketch.yaml"):
            for path in sorted(H01_APP_DIR.glob(pattern)):
                zf.write(path, path.relative_to(H01_APP_DIR).as_posix())
        zf.writestr("keys/admission_roster.json", roster_text)
        zf.writestr("keys/bridge_key.txt", bridge_text)
    tmp.replace(zip_path)
    return zip_path


def export_sketch(header: Path) -> None:
    """Export one self-contained sketch for Arduino IDE/CLI outside the source tree."""
    name = header.parent.name
    profile = {"N01": "wroom", "N02": "wroom", "N04": "demo", "N05": "demo"}.get(name, name)
    folders = ["common", profile]
    if name != "G01":
        folders.append("room")
    with zipfile.ZipFile(BUILD / f"{name}.zip", "w", compression=zipfile.ZIP_DEFLATED) as archive:
        # Keep setup/loop in C++ to avoid Arduino's automatic prototype generation.
        archive.writestr(f"{name}/{name}.ino", "// Entry points are defined in main.cpp.\n")
        archive.write(header, f"{name}/device_keys.h")
        for folder in folders:
            for path in sorted((TARGETS_DIR / folder).iterdir()):
                if path.suffix in {".cpp", ".h"} and path.name != "device_keys.h":
                    archive.write(path, f"{name}/{path.name}")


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
    parser.add_argument("--init", action="store_true", help="Create a new, independent network")
    parser.add_argument("--arduino", action="store_true", help="Also export Arduino sketch ZIPs under build/")
    args = parser.parse_args()
    if args.init and (MASTER_FILE.exists() or args.rotate_all):
        parser.error("--init requires an empty private directory and cannot rotate keys")
    if not MASTER_FILE.exists() and not args.init:
        parser.error(f"Restore {MASTER_FILE} or explicitly use --init for a new network")

    if MASTER_FILE.exists() and not args.rotate_all:
        master = json.loads(MASTER_FILE.read_text(encoding="utf-8"))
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
    if args.init or args.rotate_all or args.set_mac:
        tmp = MASTER_FILE.with_suffix(".tmp")
        tmp.write_text(json.dumps(master, indent=2) + "\n", encoding="utf-8")
        tmp.replace(MASTER_FILE)

    headers = [write_device_header(master, name) for name in DEFAULT_DEVICES]
    zip_path = write_h01_outputs(master)

    print(f"Private master: {MASTER_FILE}")
    for h in headers:
        print(f"Key header: {h}")
        if args.arduino:
            export_sketch(h)
    print(f"Wrote H01 bundle: {zip_path}")
    for name, dev in master["devices"].items():
        status = "VERIFIED" if dev.get("mac_verified") else "PLACEHOLDER"
        print(f"  {name:3s} (id={dev['node_id']:3d}) mac={dev['mac']} [{status}]")
    return 0


if __name__ == "__main__":
    sys.exit(main())

"""M27 config_validate.py - Static configuration, pin safety, ID & ACL validator."""
from __future__ import annotations

import json
from pathlib import Path
from typing import Any, Dict, List, Tuple

VALID_ROLES = {
    "authority", "backup_ui", "panel_bridge", "bridge",
    "zone_owner", "sensor_alarm", "relay", "onboarding", "camera",
}
VALID_ACTIONS = {"SET", "STOP", "ARM", "DISARM", "SET_THRESHOLD"}
FORBIDDEN_KEY_FIELDS = {"psk", "psk_hex", "pmk", "lmk", "secret", "private_key", "password"}


def _check_no_inline_secrets(obj: Any, path: str, errors: List[str]) -> None:
    if isinstance(obj, dict):
        for k, v in obj.items():
            if str(k).lower() in FORBIDDEN_KEY_FIELDS:
                errors.append(f"Secret field '{k}' must not appear in checked-in config ({path})")
            _check_no_inline_secrets(v, f"{path}.{k}", errors)
    elif isinstance(obj, list):
        for idx, item in enumerate(obj):
            _check_no_inline_secrets(item, f"{path}[{idx}]", errors)


def validate_board_config(board: Dict[str, Any]) -> Tuple[bool, List[str]]:
    errors: List[str] = []
    _check_no_inline_secrets(board, "board", errors)
    verified = bool(board.get("verified", False))
    hw_enable = bool(board.get("hardware_enable", False))
    pins = board.get("pins", {})
    if not isinstance(pins, dict):
        errors.append("board.pins must be an object")
        return False, errors

    if hw_enable and not verified:
        errors.append("hardware_enable=true is forbidden when board.verified=false")

    seen_pins: Dict[int, str] = {}
    for sig, val in pins.items():
        if val is None or val == "disabled":
            if hw_enable and sig not in ("optional_lora_bus_and_control", "status_led"):
                errors.append(f"Mandatory signal '{sig}' is null/unverified while hardware_enable=true")
            continue
        if not isinstance(val, int) or val < 0 or val > 63:
            errors.append(f"Signal '{sig}' has invalid GPIO value {val!r}")
            continue
        if val in seen_pins:
            errors.append(f"GPIO conflict: pin {val} assigned to both '{seen_pins[val]}' and '{sig}'")
        seen_pins[val] = sig
    return len(errors) == 0, errors


def validate_node_config(node: Dict[str, Any], board: Dict[str, Any] | None = None) -> Tuple[bool, List[str]]:
    errors: List[str] = []
    _check_no_inline_secrets(node, "node", errors)
    nid = node.get("node_id")
    if nid is not None and (not isinstance(nid, int) or nid <= 0 or nid >= 65535):
        errors.append(f"node_id {nid!r} is invalid or reserved (0 and 65535 are reserved)")
    if node.get("hardware_enable", False):
        if not node.get("approved", False):
            errors.append("hardware_enable=true requires approved=true")
        if board is not None and not board.get("verified", False):
            errors.append("node hardware_enable=true blocked because board.verified=false")
    if board is not None:
        ok_b, b_errs = validate_board_config(board)
        if not ok_b:
            errors.extend(b_errs)
    return len(errors) == 0, errors


def validate_registry(manifest: Dict[str, Any]) -> Tuple[bool, List[str]]:
    errors: List[str] = []
    _check_no_inline_secrets(manifest, "manifest", errors)
    if manifest.get("schema_version") != 1:
        errors.append("schema_version must equal 1")
    rev = manifest.get("registry_revision", 0)
    if not isinstance(rev, int) or rev < 1:
        errors.append("registry_revision must be >= 1")

    nodes = manifest.get("nodes", [])
    if not isinstance(nodes, list) or not nodes:
        errors.append("nodes must be a non-empty list")
        return False, errors

    by_id: Dict[int, Dict[str, Any]] = {}
    by_name: set[str] = set()
    fps: set[str] = set()
    for n in nodes:
        nid = n.get("node_id")
        name = n.get("name", "")
        role = n.get("role", "")
        fp = n.get("fingerprint_sha256", "")
        if not isinstance(nid, int) or nid <= 0 or nid >= 65535:
            errors.append(f"Invalid or reserved node_id: {nid!r}")
            continue
        if nid in by_id:
            errors.append(f"Duplicate node_id {nid}")
        if name in by_name:
            errors.append(f"Duplicate node name {name!r}")
        if role not in VALID_ROLES:
            errors.append(f"Unknown role {role!r} on node {nid}")
        if not isinstance(fp, str) or len(fp) != 64 or fp == "0" * 64:
            errors.append(f"Invalid fingerprint on node {nid}")
        elif fp in fps:
            errors.append(f"Duplicate fingerprint on node {nid}")
        by_id[nid] = n
        by_name.add(name)
        fps.add(fp)

    auth_id = manifest.get("authority_node")
    if auth_id not in by_id or by_id[auth_id].get("role") != "authority":
        errors.append(f"authority_node {auth_id!r} must exist with role 'authority'")

    # Validate pairwise edges
    seen_edges = set()
    for e in manifest.get("edges", []):
        a, b = e.get("node_a"), e.get("node_b")
        if a not in by_id or b not in by_id or a == b:
            errors.append(f"Invalid edge ({a!r}, {b!r})")
            continue
        pair = (min(a, b), max(a, b))
        if pair in seen_edges:
            errors.append(f"Duplicate edge {pair}")
        seen_edges.add(pair)

    # Validate ACL role & ownership rules
    for acl in manifest.get("acls", []):
        peer = acl.get("peer")
        rid = acl.get("resource_id")
        actions = acl.get("actions", [])
        if peer not in by_id:
            errors.append(f"ACL references unknown peer {peer!r}")
            continue
        if not isinstance(rid, int) or rid <= 0:
            errors.append(f"ACL has invalid resource_id {rid!r}")
            continue
        owner = (rid >> 16) & 0xFFFF
        local_num = rid & 0xFFFF
        if owner not in by_id or local_num == 0:
            errors.append(f"ACL resource_id {rid} has unknown owner {owner} or zero local num")
            continue
        owner_role = by_id[owner].get("role")
        if owner_role in ("bridge", "relay"):
            errors.append(f"Bridge/relay node {owner} cannot own actuator ACL resource {rid}")
        if not by_id[owner].get("approved", False) or by_id[owner].get("revoked", False):
            errors.append(f"Unapproved/revoked node {owner} cannot grant ACLs")
        if by_id[peer].get("revoked", False):
            errors.append(f"Revoked peer {peer} cannot hold active ACLs")
        if any(a not in VALID_ACTIONS for a in actions):
            errors.append(f"Invalid action in ACL for peer {peer} resource {rid}")
        # Ensure peer & owner actually share a provisioned PSK edge
        if (min(peer, owner), max(peer, owner)) not in seen_edges:
            errors.append(f"ACL ({peer} -> {owner}) lacks a provisioned pairwise PSK edge")

    return len(errors) == 0, errors


def validate_files(manifest_path: Path, board_paths: List[Path], node_paths: List[Path]) -> Tuple[bool, List[str]]:
    errors: List[str] = []
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    ok, errs = validate_registry(manifest)
    if not ok:
        errors.extend(errs)
    for bp in board_paths:
        ok_b, b_errs = validate_board_config(json.loads(bp.read_text(encoding="utf-8")))
        if not ok_b:
            errors.extend(f"{bp.name}: {e}" for e in b_errs)
    for np in node_paths:
        ok_n, n_errs = validate_node_config(json.loads(np.read_text(encoding="utf-8")))
        if not ok_n:
            errors.extend(f"{np.name}: {e}" for e in n_errs)
    return len(errors) == 0, errors


if __name__ == "__main__":
    import sys
    if len(sys.argv) < 2:
        print("Usage: python config_validate.py <manifest.json> [board.json ...] [node.json ...]")
        sys.exit(2)
    m_path = Path(sys.argv[1])
    rest = [Path(p) for p in sys.argv[2:]]
    boards = [p for p in rest if "board" in p.name]
    nodes = [p for p in rest if "node" in p.name]
    ok, errs = validate_files(m_path, boards, nodes)
    if not ok:
        for err in errs:
            print(f"ERROR: {err}", file=sys.stderr)
        sys.exit(1)
    print(f"OK: {m_path} validated")


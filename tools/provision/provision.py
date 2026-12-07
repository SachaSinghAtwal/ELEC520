"""M27 provision.py - OS-CSPRNG key provisioning, COBS+CRC32C serial framing, and staged policy lifecycle.

Required public operations (M27 sheet):
  validate(), provision(), prepare_revision() / prepareRevision(), activate(), revoke()
All generated secret material is stored ONLY under an untracked local directory (secrets_local/)
and is ALWAYS redacted from printed output and checked-in manifests.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import secrets
import struct
import sys
from dataclasses import dataclass, field
from pathlib import Path
from typing import Dict, Iterable, List, Optional, Set, Tuple

from config_validate import validate_files, validate_registry


def crc32c(data: bytes) -> int:
    c = 0xFFFFFFFF
    for b in data:
        c ^= b
        for _ in range(8):
            c = (c >> 1) ^ (0x82F63B78 & (0 - (c & 1)))
    return c ^ 0xFFFFFFFF


def cobs_encode_envelope(msg_type: int, seq: int, payload: bytes) -> bytes:
    """Matches COMMS/components/serial_link/src/serial_link.cpp wire framing."""
    if len(payload) > 256:
        raise ValueError("Serial payload exceeds 256 bytes")
    raw = struct.pack(">BBHI", 1, msg_type, len(payload), seq) + payload
    raw += struct.pack(">I", crc32c(raw))
    out = bytearray([0])
    code_idx = 0
    code = 1
    for b in raw:
        if b == 0:
            out[code_idx] = code
            code_idx = len(out)
            out.append(0)
            code = 1
        else:
            out.append(b)
            code += 1
            if code == 255:
                out[code_idx] = code
                code_idx = len(out)
                out.append(0)
                code = 1
    out[code_idx] = code
    out.append(0)
    return bytes(out)


def redact_secrets_dict(obj: dict) -> dict:
    """Returns a deep-redacted copy safe for logs and public manifests."""
    redacted = {}
    for k, v in obj.items():
        lk = k.lower()
        if any(tok in lk for tok in ("psk", "pmk", "lmk", "secret", "token", "key_hex")):
            if isinstance(v, str):
                h = hashlib.sha256(bytes.fromhex(v)).hexdigest()[:12] if len(v) in (32, 64) else "nonhex"
                redacted[k] = f"[REDACTED sha256:{h}]"
            else:
                redacted[k] = "[REDACTED]"
        elif isinstance(v, dict):
            redacted[k] = redact_secrets_dict(v)
        elif isinstance(v, list):
            redacted[k] = [redact_secrets_dict(i) if isinstance(i, dict) else i for i in v]
        else:
            redacted[k] = v
    return redacted


@dataclass
class StagedRevision:
    revision: int
    required_peers: Set[int]
    acked_peers: Set[int] = field(default_factory=set)
    manifest: dict = field(default_factory=dict)
    activated: bool = False


class ProvisioningManager:
    def __init__(self, secret_store_dir: Path) -> None:
        self.secret_store_dir = Path(secret_store_dir)
        self.staged: Optional[StagedRevision] = None

    def validate(self, manifest: dict) -> Tuple[bool, List[str]]:
        return validate_registry(manifest)

    def provision(self, manifest: dict, targets: Optional[Iterable[int]] = None) -> Dict[str, object]:
        ok, errs = self.validate(manifest)
        if not ok:
            raise ValueError("; ".join(errs))

        self.secret_store_dir.mkdir(parents=True, exist_ok=True)
        try:
            os.chmod(self.secret_store_dir, 0o700)
        except OSError:
            pass

        nodes_by_id = {n["node_id"]: n for n in manifest["nodes"]}
        target_set = set(targets) if targets is not None else set(nodes_by_id.keys())
        for tid in target_set:
            if tid not in nodes_by_id:
                raise ValueError(f"Target node_id {tid} not present in manifest")

        # Generate unique OS CSPRNG 32-byte PSKs per edge + 16-byte ESP-NOW PMK/LMK per link
        edge_secrets: Dict[Tuple[int, int], Dict[str, str]] = {}
        for edge in manifest["edges"]:
            pair = (min(edge["node_a"], edge["node_b"]), max(edge["node_a"], edge["node_b"]))
            psk = secrets.token_bytes(32)
            lmk = secrets.token_bytes(16) if edge.get("espnow_link") else b""
            edge_secrets[pair] = {
                "psk_hex": psk.hex(),
                "lmk_hex": lmk.hex(),
            }
        espnow_pmk = secrets.token_bytes(16).hex()

        written_files: List[str] = []
        serial_packets: Dict[int, bytes] = {}
        for nid in sorted(target_set):
            node_edges = []
            for (a, b), sec in edge_secrets.items():
                if nid in (a, b):
                    peer = b if a == nid else a
                    node_edges.append({
                        "peer": peer,
                        "peer_fingerprint": nodes_by_id[peer]["fingerprint_sha256"],
                        "psk_hex": sec["psk_hex"],
                        "lmk_hex": sec["lmk_hex"],
                    })
            node_acls = [
                a for a in manifest["acls"]
                if (a["resource_id"] >> 16) == nid
            ]
            secret_doc = {
                "node_id": nid,
                "name": nodes_by_id[nid]["name"],
                "registry_revision": manifest["registry_revision"],
                "local_fingerprint": nodes_by_id[nid]["fingerprint_sha256"],
                "espnow_pmk_hex": espnow_pmk,
                "edges": node_edges,
                "acls": node_acls,
            }
            out_path = self.secret_store_dir / f"{nodes_by_id[nid]['name']}_secrets.json"
            out_path.write_text(json.dumps(secret_doc, indent=2) + "\n", encoding="utf-8")
            try:
                os.chmod(out_path, 0o600)
            except OSError:
                pass
            written_files.append(str(out_path))
            # Build bounded serial provisioning frame (chunks <= 256 B; header summary here)
            summary_payload = struct.pack(">HI", nid, manifest["registry_revision"]) + bytes.fromhex(nodes_by_id[nid]["fingerprint_sha256"])
            serial_packets[nid] = cobs_encode_envelope(msg_type=0xA1, seq=manifest["registry_revision"], payload=summary_payload)

        canonical = json.dumps(manifest, sort_keys=True, separators=(",", ":")).encode("utf-8")
        config_hash = hashlib.sha256(canonical).hexdigest()
        return {
            "config_hash": config_hash,
            "registry_revision": manifest["registry_revision"],
            "provisioned_nodes": sorted(target_set),
            "secret_files": written_files,
            "serial_packet_sizes": {k: len(v) for k, v in serial_packets.items()},
        }

    def prepare_revision(self, new_manifest: dict, required_peers: Iterable[int]) -> StagedRevision:
        ok, errs = self.validate(new_manifest)
        if not ok:
            raise ValueError("; ".join(errs))
        self.staged = StagedRevision(
            revision=new_manifest["registry_revision"],
            required_peers=set(required_peers),
            manifest=new_manifest,
        )
        return self.staged

    prepareRevision = prepare_revision

    def record_peer_ack(self, peer_id: int, revision: int) -> None:
        if self.staged and self.staged.revision == revision and peer_id in self.staged.required_peers:
            self.staged.acked_peers.add(peer_id)

    def activate(self, revision: int) -> Tuple[bool, List[int]]:
        if not self.staged or self.staged.revision != revision:
            raise ValueError("No matching staged revision")
        missing = sorted(self.staged.required_peers - self.staged.acked_peers)
        if missing:
            return False, missing
        self.staged.activated = True
        return True, []

    def revoke(self, manifest: dict, revoked_node: int) -> dict:
        updated = json.loads(json.dumps(manifest))
        found = False
        for n in updated["nodes"]:
            if n["node_id"] == revoked_node:
                n["revoked"] = True
                n["approved"] = False
                found = True
        if not found:
            raise ValueError(f"Unknown node_id {revoked_node}")
        updated["acls"] = [
            a for a in updated["acls"]
            if a["peer"] != revoked_node and ((a["resource_id"] >> 16) & 0xFFFF) != revoked_node
        ]
        updated["registry_revision"] = int(updated["registry_revision"]) + 1
        return updated


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(description="ELEC520 M27 provisioning & policy lifecycle CLI")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_val = sub.add_parser("validate", help="Validate registry manifest, board.json, and node.json")
    p_val.add_argument("--manifest", required=True, type=Path)
    p_val.add_argument("--board", action="append", default=[], type=Path)
    p_val.add_argument("--node", action="append", default=[], type=Path)

    p_prov = sub.add_parser("provision", help="Generate CSPRNG secrets into untracked directory")
    p_prov.add_argument("--manifest", required=True, type=Path)
    p_prov.add_argument("--out-dir", default=Path("secrets_local"), type=Path)
    p_prov.add_argument("--target", action="append", default=[], type=int)

    p_rev = sub.add_parser("revoke", help="Produce redacted revoked manifest JSON with incremented revision")
    p_rev.add_argument("--manifest", required=True, type=Path)
    p_rev.add_argument("--node-id", required=True, type=int)
    p_rev.add_argument("--out", type=Path)

    args = parser.parse_args(argv)
    if args.cmd == "validate":
        ok, errs = validate_files(args.manifest, args.board, args.node)
        if not ok:
            for e in errs:
                print(f"ERROR: {e}", file=sys.stderr)
            return 1
        print(json.dumps({"ok": True, "manifest": str(args.manifest)}))
        return 0
    if args.cmd == "provision":
        manifest = json.loads(args.manifest.read_text(encoding="utf-8"))
        summary = ProvisioningManager(args.out_dir).provision(
            manifest, targets=args.target if args.target else None
        )
        print(json.dumps(redact_secrets_dict(summary), indent=2))
        return 0
    if args.cmd == "revoke":
        manifest = json.loads(args.manifest.read_text(encoding="utf-8"))
        mgr = ProvisioningManager(Path("secrets_local"))
        updated = mgr.revoke(manifest, args.node_id)
        if args.out:
            args.out.write_text(json.dumps(redact_secrets_dict(updated), indent=2) + "\n", encoding="utf-8")
        print(json.dumps(redact_secrets_dict(updated), indent=2))
        return 0
    return 2


if __name__ == "__main__":
    raise SystemExit(main())


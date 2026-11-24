"""Python 3 cross-language verification tests for M05 (m05_security.py) and M27 (provision.py / config_validate.py)."""
from __future__ import annotations

import hashlib
import json
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "services" / "security_py"))
sys.path.insert(0, str(ROOT / "tools" / "provision"))

import m05_security as m05  # noqa: E402
from config_validate import validate_board_config, validate_node_config, validate_registry  # noqa: E402
from provision import ProvisioningManager, cobs_encode_envelope, redact_secrets_dict  # noqa: E402


def test_m05_golden_vectors() -> None:
    doc = json.loads((ROOT / "components/security/vectors/session_vectors.json").read_text(encoding="utf-8"))
    assert doc["warning"] == "TEST_VECTOR_ONLY_NOT_FOR_DEPLOYMENT"
    h = doc["session_handshake"]
    psk = bytes.fromhex(h["psk_hex"])
    init_fp = bytes.fromhex(h["initiator_fp_hex"])
    resp_fp = bytes.fromhex(h["responder_fp_hex"])
    init_nonce = bytes.fromhex(h["initiator_nonce_hex"])
    resp_nonce = bytes.fromhex(h["responder_nonce_hex"])
    hs_id_bytes = h["handshake_id"].to_bytes(4, "big")

    t = m05.build_transcript(
        init_nonce, resp_nonce, int(h["initiator_boot"]), int(h["responder_boot"]),
        h["initiator_id"], h["responder_id"], init_fp, resp_fp,
    )
    assert t.hex() == h["transcript_hex"]
    keys = m05.derive_session_keys(psk, t)
    assert keys.k_i2r.hex() == h["k_i2r_hex"]
    assert keys.k_r2i.hex() == h["k_r2i_hex"]
    assert keys.p_i2r.hex() == h["p_i2r_hex"]
    assert keys.p_r2i.hex() == h["p_r2i_hex"]
    assert str(keys.session_id) == h["session_id_dec"]

    # Deterministic handshake round-trip
    init_rng = iter([init_nonce, hs_id_bytes]).__next__
    resp_rng = iter([resp_nonce]).__next__

    a01 = m05.M05SecurityPython(
        h["initiator_id"], int(h["initiator_boot"]), init_fp,
        [m05.PeerRecord(h["responder_id"], psk, resp_fp)],
    )
    z01 = m05.M05SecurityPython(
        h["responder_id"], int(h["responder_boot"]), resp_fp,
        [m05.PeerRecord(h["initiator_id"], psk, init_fp, is_authority=True)],
        acls=[(h["initiator_id"], 16842755, 1)],
    )
    f1 = a01.initiate(h["responder_id"], rng=init_rng)
    assert f1.hex() == h["hs_init_hex"]
    f2 = z01.consume_handshake(h["initiator_id"], f1, rng=resp_rng)
    assert f2 is not None and f2.hex() == h["hs_resp_hex"]
    f3 = a01.consume_handshake(h["responder_id"], f2)
    assert f3 is not None and f3.hex() == h["hs_confirm_hex"]
    assert z01.consume_handshake(h["initiator_id"], f3) is None

    df1 = a01.seal(h["responder_id"], 4, 1, bytes.fromhex(doc["data_frames"]["command_i2r"]["plaintext_hex"]))
    assert df1.hex() == doc["data_frames"]["command_i2r"]["frame_hex"]
    mt, fl, pt = z01.open(h["initiator_id"], df1)
    assert mt == 4 and fl == 1 and pt.hex() == doc["data_frames"]["command_i2r"]["plaintext_hex"]
    sid = z01.sessions[h["initiator_id"]].session_id
    assert z01.authorise(h["initiator_id"], sid, 16842755, 1)
    assert not z01.authorise(h["initiator_id"], sid, 16842755, 3)

    # Policy control golden matches (0x91 callout, 0x92 update, 0x93 ack)
    pc = doc["policy_control"]
    co = a01.verify_callout(h["responder_id"], bytes.fromhex(pc["callout_frame_hex"]))
    assert co["request_id"] == int(pc["request_id_dec"])
    grants = [(g["peer"], g["lease_ms"], bytes.fromhex(g["fingerprint_hex"])) for g in pc["grants"]]
    up = a01.build_policy_update(
        pc["target_id"], bytes.fromhex(pc["target_boot_token_hex"]),
        int(pc["revision"]), int(pc["request_id_dec"]), False, grants,
    )
    assert up.hex() == pc["signed_update_frame_hex"]
    ack = a01.verify_applied_ack(h["responder_id"], bytes.fromhex(pc["applied_ack_frame_hex"]))
    assert ack["revision"] == int(pc["revision"])

    z01.invalidate_session(h["initiator_id"])
    assert not z01.authorise(h["initiator_id"], sid, 16842755, 1)

    # Every negative vector rejected
    for nv in doc["negative_vectors"]:
        if nv["name"].startswith("tampered_hs") or nv["name"].startswith("tampered_policy"):
            continue
        try:
            z01.open(h["initiator_id"], bytes.fromhex(nv["frame_hex"]))
            raise AssertionError(f"Expected rejection for {nv['name']}")
        except m05.SecurityError:
            pass


def test_m27_provisioning_and_validation() -> None:
    manifest = json.loads((ROOT / "tools/provision/examples/fleet_manifest.example.json").read_text(encoding="utf-8"))
    ok, errs = validate_registry(manifest)
    assert ok, errs

    # Unverified board with hardware_enable=true MUST fail
    n01_board = json.loads((ROOT / "targets/N01/board.json").read_text(encoding="utf-8"))
    assert validate_board_config(n01_board)[0]
    bad_board = dict(n01_board, hardware_enable=True)
    assert not validate_board_config(bad_board)[0]

    n01_node = json.loads((ROOT / "targets/N01/node.json").read_text(encoding="utf-8"))
    assert validate_node_config(n01_node, n01_board)[0]

    # Duplicate node ID rejected
    dup_manifest = json.loads(json.dumps(manifest))
    dup_manifest["nodes"][1]["node_id"] = dup_manifest["nodes"][0]["node_id"]
    assert not validate_registry(dup_manifest)[0]

    with tempfile.TemporaryDirectory() as tmp:
        mgr = ProvisioningManager(Path(tmp) / "secrets")
        summary = mgr.provision(manifest, targets=[6, 257, 769])
        assert summary["provisioned_nodes"] == [6, 257, 769]
        z01_sec = json.loads((Path(tmp) / "secrets" / "Z01_secrets.json").read_text(encoding="utf-8"))
        redacted = redact_secrets_dict(z01_sec)
        assert z01_sec["espnow_pmk_hex"] not in json.dumps(redacted)

        # Staged revision cannot activate when peer ACK is absent
        rev2 = json.loads(json.dumps(manifest))
        rev2["registry_revision"] = 2
        mgr.prepare_revision(rev2, required_peers=[257, 258])
        mgr.record_peer_ack(257, 2)
        ok_act, missing = mgr.activate(2)
        assert not ok_act and missing == [258]
        mgr.record_peer_ack(258, 2)
        ok_act2, missing2 = mgr.activate(2)
        assert ok_act2 and missing2 == []

        # Revocation removes ACLs and bumps revision
        rev3 = mgr.revoke(rev2, 257)
        assert rev3["registry_revision"] == 3
        assert all(a["peer"] != 257 and (a["resource_id"] >> 16) != 257 for a in rev3["acls"])

    # COBS serial envelope roundtrip framing check (ends with 0x00, no internal 0x00)
    pkt = cobs_encode_envelope(0xA1, 1, b"hello\x00world")
    assert pkt.endswith(b"\x00") and 0 not in pkt[:-1]


if __name__ == "__main__":
    test_m05_golden_vectors()
    test_m27_provisioning_and_validation()
    print("PASS test_vectors.py")


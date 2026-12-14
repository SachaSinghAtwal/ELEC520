# Check the expected behaviour of vectors. Bench margin note from Hayden.
"""Python 3 verification tests for Simple8 Per-Device + Gatekeeper KeyBank."""
from __future__ import annotations

import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "services" / "security_py"))

import m05_security as m05  # noqa: E402


def main() -> None:
    mac_n01 = bytes.fromhex("020000000006")
    mac_rogue = bytes.fromhex("029999999999")
    bank = m05.KeyBank()
    bank.add(6, 0xA6, mac_n01, allowed=True)

    gk = m05.M05SecurityPython(769, 1, 0x01, [], is_gatekeeper=True)
    n01 = m05.M05SecurityPython(6, 1, 0xA6, [m05.PeerRecord(769, verified=False)], local_mac=mac_n01)

    req = n01.build_join_request(769)
    assert req.hex() == "0194000000060301a602000000000600019fa4"
    allowed, node, resp = gk.handle_join_request(bank, req)
    assert allowed and node == 6 and resp.hex() == "0195000003010006010001bcf7"
    assert n01.consume_join_response(769, resp)

    # Stolen key + rogue MAC is blocked by KeyBank
    rogue = m05.M05SecurityPython(6, 1, 0xA6, [m05.PeerRecord(769, verified=False)], local_mac=mac_rogue)
    r_allowed, _, r_resp = gk.handle_join_request(bank, rogue.build_join_request(769))
    assert not r_allowed and r_resp.hex() == "01950000030100060000018bc7"
    assert not rogue.consume_join_response(769, r_resp)

    # Arduino LoRa "NODE_2_OK" frame cross-check
    lora_gk = m05.M05SecurityPython(1, 1, 0x01, [m05.PeerRecord(2, key=0xA1, verified=True)], is_gatekeeper=True)
    lora_n2 = m05.M05SecurityPython(2, 1, 0xA1, [m05.PeerRecord(1, verified=True)])
    lf = lora_n2.seal(1, 1, 0, b"NODE_2_OK")
    assert lf.hex() == "010100000002000100010009eeeee6e6fb97f9e8e3ce0d"
    mt, fl, pt = lora_gk.open(2, lf)
    assert mt == 1 and fl == 0 and pt == b"NODE_2_OK"

    # Tamper & replay rejected
    tampered = bytearray(lf)
    tampered[12] ^= 0x01
    for bad in (bytes(tampered), lf):
        try:
            lora_gk.open(2, bad)
            raise AssertionError("Expected SecurityError")
        except m05.SecurityError:
            pass

    # Dynamic block revokes traffic
    gk.block_peer(6)
    try:
        gk.seal(6, 1, 0, b"hi")
        raise AssertionError("Expected blocked peer rejection")
    except m05.SecurityError:
        pass

    print("PASS test_vectors.py")


if __name__ == "__main__":
    main()

"""Exercise the H01 decoder with local test frames, without hardware or real keys."""
import asyncio
import importlib.util
from types import SimpleNamespace
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import AsyncMock, MagicMock, patch


class PacketFlow(unittest.TestCase):
    def setUp(self):
        src = Path(__file__).resolve().parents[2] / "targets/H01/AetherDashboardApp/python"
        spec = importlib.util.spec_from_file_location("h01_test", src / "main.py")
        self.app = app = importlib.util.module_from_spec(spec)
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        app.__file__ = str(Path(temp.name) / "python/main.py")
        mocks = {key: MagicMock() for key in (
            "fastapi", "fastapi.responses", "arduino.app_utils", "arduino.app_bricks.web_ui")}
        with patch.dict(sys.modules, mocks), patch.object(sys, "path", [str(src), *sys.path]), \
                patch("threading.Thread.start"), patch.dict("os.environ", {
                    "ELEC520_ADMISSION_FILE": "", "ELEC520_BRIDGE_KEY_FILE": ""}):
            spec.loader.exec_module(app)
        app.bridge_key = b"t" * 32
        app.admission = MagicMock()
        app.admission.provisioned.return_value = True
        app.gateway["online"] = True

    def review(self, token, approve=True):
        request = SimpleNamespace(headers={"content-type": "application/json"},
                                  json=AsyncMock(return_value={"review": token, "approve": approve}))
        return asyncio.run(self.app.api_review_join(request))

    def test_denied_join(self):
        a = self.app
        mac = bytes.fromhex("020000000001")
        def report(serial, forged=False):
            body = a.DENIAL.pack(2, serial, 257, mac, 2)
            tag = bytes(32) if forged else a.bridge_tag(b"denied", body)
            a.on_gw_rx(a.frame_envelope(a.T_DENIED_JOIN, body + tag).hex())
        report(1, True)
        self.assertFalse(a.registry["pending_joins"])
        report(1)
        a.load_registry()
        report(1)
        report(2)
        item, = a.api_health()["pending_joins"]
        self.assertEqual((item["count"], item["source"]), (2, "LoRa"))
        self.assertFalse(a.registry["blocked"])
        self.assertFalse(a.nodes)
        token = item["review"]
        self.review(token, False)
        with patch.object(a, "save_registry", return_value=False):
            self.review(token)
        self.assertTrue(a.registry["pending_joins"])
        self.assertEqual(self.review(token), {"retry_approved": True})
        a.load_registry()
        report(2)
        self.assertFalse(a.registry["pending_joins"])
        report(3)
        self.review(token)
        self.assertTrue(a.registry["pending_joins"])

    def test_proof_requires_review_and_new_challenge(self):
        a = self.app
        roster = Path(a.DATA_DIR) / "test.json"
        roster.write_text('{"257":{"mac":"020000000001","secret":"' + '11'*32 + '"}}')
        a.admission = a.load_authority(roster)
        mac = bytes.fromhex("020000000001")
        hello = struct.pack(">BHQQ", 1, 257, 3, 42)
        def receive(body):
            payload = body + a.bridge_tag(b"admission", body)
            a.on_gw_rx(a.frame_envelope(a.T_ADMISSION_RX, payload).hex())
        receive(bytes.fromhex("020000000002") + hello)
        self.assertFalse(a.admission._pending)
        receive(mac + hello)
        first = a.admission._pending[257][1].transcript
        receive(mac + b"\x03" + first + bytes(32))
        receive(mac + hello)
        self.assertFalse(a.admission._pending)
        unknown, failed = a.api_health()["pending_joins"]
        self.review(failed["review"])
        self.assertEqual(a.api_health()["pending_joins"], [unknown])
        receive(mac + hello)
        self.assertNotEqual(a.admission._pending[257][1].transcript, first)
        self.review(unknown["review"])
        self.assertFalse(a.admission.matches(257, bytes.fromhex("020000000002")))

    def test_window_control_requires_ready_room_and_signed_command(self):
        a = self.app
        now = a.time.monotonic()
        a.gateway.update(last_seen=now, verified_clock=(8, 500, now, True))
        for node in (257, 258):
            def report(seq, flags):
                data = struct.pack(">HQIBBHII", node, 4, seq, 2, flags, 15, 3, 7)
                frame = a.frame_envelope(a.T_VERIFIED_TELEMETRY, data + a.bridge_tag(b"telemetry", data))
                a.on_gw_rx(frame.hex())
            report(1, 1)
            room, res = a._find_resource(f"n{node}-r2")
            self.assertFalse(res["writable"])
            report(2, 3)
            self.assertEqual(room["resources"][1]["value"], 10000)
            self.assertEqual((res["writable"], res["min"], res["max"]), (True, 15, 75))
            body = dict(command_id=f"{node:032x}", resource_id=f"n{node}-r2", action="SET",
                        value=45, expected_owner_boot_id="4", expected_state_version=7)
            def post(**changes):
                request = SimpleNamespace(json=AsyncMock(return_value={**body, **changes}))
                asyncio.run(a.api_post_command(request))
            with patch.object(a, "send_record", return_value=True) as send:
                post(value=14)
                post(value=76)
                post(expected_state_version=3)
                post(lease_ms=600000)
                send.assert_not_called()
                post()
                send.assert_called_once()
                kind, payload = send.call_args.args
                self.assertEqual(kind, a.T_VERIFIED_COMMAND)
                self.assertEqual(payload[-32:], a.bridge_tag(b"command", payload[:-32]))
                self.assertEqual(struct.unpack_from(">HHHiQII", payload, 16), (node, 2, 1, 45, 4, 7, 0))
            report(3, 0)
            self.assertFalse(res["writable"])

    def test_accepted_only(self):
        a = self.app
        data = struct.pack(">HQIBBihH", 259, 4, 12, 1, 1, 2080, 0, 2410)
        tag = a.bridge_tag(b"telemetry", data)
        frame = a.frame_envelope(a.T_VERIFIED_TELEMETRY, data + tag)
        a.on_gw_rx(frame[:8].hex())
        self.assertFalse(a.api_packets()["events"])
        a.on_gw_rx(frame[8:].hex())
        event, = a.api_packets()["events"]
        self.assertEqual(set(event), {"id", "ms", "kind", "bytes", "node", "out", "seq"})
        self.assertEqual((event["node"], event["seq"], event["kind"], event["bytes"]),
                         (259, 12, "Sensor", len(frame)))
        a.on_gw_rx(frame.hex())
        a.on_gw_rx(a.frame_envelope(a.T_VERIFIED_TELEMETRY, data + bytes(32)).hex())
        a.registry["blocked"].append(259)
        a.on_gw_rx(frame.hex())
        self.assertEqual(a.link["telemetry_replayed"], 1)
        self.assertEqual(a.link["bridge_auth_dropped"], 1)
        self.assertEqual(a.link["blocked_dropped"], 1)
        self.assertFalse(a.api_packets(event["id"])["events"])

    def test_sent_only_after_bridge_write(self):
        a = self.app
        a.send_record(a.T_SCAN_REQ, bytes(36))
        a.send_record(a.T_VERIFIED_POLICY, bytes(38))
        self.assertFalse(a.packet_log)
        a.Bridge.call.side_effect = [OSError(), None]
        with patch.object(a.tx_queue, "get", side_effect=[
                a.tx_queue.get_nowait(), a.tx_queue.get_nowait(), StopIteration]):
            with self.assertRaises(StopIteration):
                a.tx_worker()
        self.assertEqual([(e["kind"], e["out"]) for e in a.packet_log], [("Policy", True)])

    def test_bounded_and_expiring(self):
        a = self.app
        for _ in range(600):
            a.record_packet("Status", 45)
        self.assertEqual(len(a.packet_log), 512)
        self.assertEqual(len(a.api_packets(598)["events"]), 2)
        with patch.object(a.time, "monotonic", return_value=a.time.monotonic() + 31):
            self.assertFalse(a.api_packets()["events"])


if __name__ == "__main__":
    unittest.main()

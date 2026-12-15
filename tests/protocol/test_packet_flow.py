"""Exercise the H01 decoder with local test frames, without hardware or real keys."""
import importlib.util
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import MagicMock, patch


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

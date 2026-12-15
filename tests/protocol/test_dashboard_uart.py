# Check the expected behaviour of dashboard uart. Bench margin note from dillen.
"""Exercise the App Lab API and its M15 boundary without Arduino hardware."""

import asyncio
import hmac
import itertools
import json
import runpy
import sqlite3
import struct
import sys
import tempfile
import unittest
from contextlib import closing
from pathlib import Path
from types import ModuleType, SimpleNamespace
from unittest.mock import Mock, patch
from test_admission import MAC, SECRET, node_tag
from test_virtual_rooms import House


SOURCE = Path(__file__).resolve().parents[2] / "targets/H01/AetherDashboardApp/python/main.py"
ROOM = 65000
BRIDGE_KEY = bytes(range(64, 96))


class Request:
    headers = {"content-type": "application/json"}
    def __init__(self, body):
        self.body = body

    async def json(self):
        return self.body


def string(value):
    encoded = value.encode()
    return bytes([len(encoded)]) + encoded


def bridge_packet(purpose, payload):
    return payload + hmac.digest(BRIDGE_KEY, b"ELEC520 bridge " + purpose + b" v1\0" + payload, "sha256")


class DashboardUART(unittest.TestCase):
    def setUp(self):
        temp = Path(self.enterContext(tempfile.TemporaryDirectory()))
        source = temp / "python" / "main.py"
        source.parent.mkdir()
        source.write_bytes(SOURCE.read_bytes())
        roster = temp / "provisioning.json"
        roster.write_text(json.dumps({
            "257": {"mac": MAC.hex(), "secret": SECRET.hex()},
            "259": {"mac": (MAC[:-1] + b"\x56").hex(), "secret": bytes(range(32, 64)).hex()},
        }))
        stubs = {}
        for name, attributes in {
            "fastapi": {"Request": Request},
            "fastapi.responses": {"JSONResponse": lambda content, status_code: SimpleNamespace(
                content=content, status_code=status_code)},
            "arduino.app_utils": {"App": Mock(), "Bridge": Mock(), "Logger": Mock()},
            "arduino.app_bricks.web_ui": {"WebUI": Mock()},
        }.items():
            stubs[name] = ModuleType(name)
            vars(stubs[name]).update(attributes)
        with patch.dict(sys.modules, stubs), patch("threading.Thread"), patch.dict(
            "os.environ", {"ELEC520_ADMISSION_FILE": str(roster), "ELEC520_BRIDGE_KEY_FILE": ""}
        ):
            dashboard = runpy.run_path(str(source))
        self.app = dashboard["on_gw_rx"].__globals__
        self.sequence = itertools.count()
        self.now = 100.0
        self.enterContext(patch("time.monotonic", side_effect=lambda: self.now))

    def send(self, kind, payload, corrupt=False):
        header = struct.pack(">BBHI", 1, kind, len(payload), next(self.sequence))
        body = header + payload
        crc = self.app["crc32c"](body) ^ int(corrupt)
        frame = self.app["cobs_encode"](body + struct.pack(">I", crc)) + b"\0"
        for offset in range(0, len(frame), 7):
            self.app["on_gw_rx"](frame[offset:offset + 7].hex())

    def gateway(self):
        self.send(0x21, struct.pack(">IQBIIIIII", 2000, 1, 2, 0, 0, 0, 0, 0, 0) + string("fixture"))

    def room(self, boot=1):
        self.send(0x30, struct.pack(">HQI", ROOM, boot, 1) + string("SELF-TEST (simulated)") + string("fixture"))
        self.send(0x31, struct.pack(">HHHBiii", ROOM, 2, ROOM, 1, 100, 0, 10000)
                  + string("light") + string("Light") + string("%"))
        self.value(5000, 1)

    def value(self, value, version, corrupt=False):
        self.send(0x32, struct.pack(">HHBBiI", ROOM, 2, 0, 1, value, version), corrupt)

    def command(self, byte, boot=1, version=1):
        body = {"command_id": byte * 16, "resource_id": f"n{ROOM}-r2", "action": "SET",
                "value": 6500, "expected_owner_boot_id": boot, "expected_state_version": version,
                "ttl_ms": 1000}
        return asyncio.run(self.app["api_post_command"](Request(body)))

    def test_queued_command_requires_result_and_duplicate_id_is_not_requeued(self):
        self.gateway()
        self.room()
        result = self.command("81")
        self.assertEqual((result.status_code, result.content["status"]), (202, "QUEUED"))
        self.assertEqual(self.command("81").content["status"], "QUEUED")
        outbound = self.app["tx_queue"]
        records = []
        while not outbound.empty():
            records.append(self.app["cobs_decode"](bytes.fromhex(outbound.get_nowait()[1])[:-1]))
        commands = [record for record in records if record[1] == 0xA1]
        self.assertEqual(len(commands), 1)
        self.assertEqual(commands[0][8:-4], bytes.fromhex("81" * 16)
                         + struct.pack(">HHHiQIII", ROOM, 2, 1, 6500, 1, 1, 0, 1000))
        self.send(0x34, bytes.fromhex("81" * 16) + struct.pack(">HiI", 2, 6500, 2) + string(""))
        self.assertEqual(self.app["api_get_command"]("81" * 16)["status"], "APPLIED")

    def test_crc_drop_outage_and_recovery(self):
        self.gateway()
        self.room()
        state = self.app["api_resource_state"]
        self.value(9900, 2, corrupt=True)
        self.assertEqual(self.app["link"]["crc_errors"], 1)
        self.assertEqual(state(f"n{ROOM}-r2")["value"], 5000)
        self.now += 7
        self.assertEqual(self.command("82").status_code, 503)
        self.gateway()
        self.value(6000, 2)
        self.assertEqual(state(f"n{ROOM}-r2")["value"], 6000)
        self.assertEqual(self.command("82", version=2).status_code, 202)

    def test_reboot_rejects_stale_owner_and_revocation_survives_reload(self):
        self.gateway()
        self.room()
        self.room(boot=2)
        self.assertEqual(self.command("83").status_code, 409)
        self.app["api_revoke"](ROOM)
        self.room(boot=2)
        self.assertEqual(self.app["api_resource_state"](f"n{ROOM}-r2").status_code, 404)
        self.app["registry"] = {}
        self.app["load_registry"]()
        self.assertIn(ROOM, self.app["registry"]["blocked"])

    def test_modeled_button_sensor_and_dashboard_control_share_live_room_state(self):
        self.gateway()
        house = House()
        node = 257
        resource_id = f"n{node}-r1"
        room = house.room["N01"]
        self.send(0x30, struct.pack(">HQI", node, 1, 1) + string("Room A (simulated)") + string("fixture"))
        for number, kind, label, unit, scale, maximum in [
            (1, "light", "Light", "%", 100, 10000),
            (2, "cover", "Commanded window", "°", 1, 75),
        ]:
            self.send(0x31, struct.pack(">HHHBiii", node, number, node, 1, scale, 0, maximum)
                      + string(kind) + string(label) + string(unit))

        room.button(1, house.now)
        self.send(0x32, struct.pack(">HHBBiI", node, 1, 0, 1, 10000 * room.light, 2))
        house.deliver("N03", (1, 1), 2700, True, "espnow")
        self.send(0x32, struct.pack(">HHBBiI", node, 2, 0, 1, 75 if room.window_open else 15, 2))
        self.assertEqual(self.app["api_resource_state"](resource_id)["value"], 10000)
        self.assertEqual(self.app["api_resource_state"](f"n{node}-r2")["value"], 75)

        command_id = "84" * 16
        command = Request({"command_id": command_id, "resource_id": resource_id, "action": "SET",
                           "value": 0, "expected_owner_boot_id": 1, "expected_state_version": 2})
        accepted = asyncio.run(self.app["api_post_command"](command))
        self.assertEqual((accepted.status_code, accepted.content["status"]), (202, "QUEUED"))
        queue = self.app["tx_queue"]
        while not queue.empty():
            record = self.app["cobs_decode"](bytes.fromhex(queue.get_nowait()[1])[:-1])
            if record[1] == 0xA1:
                break
        else:
            self.fail("missing outbound room command")
        self.assertEqual(record[8:24], bytes.fromhex(command_id))
        owner, resource, action, value, boot, version, _, _ = struct.unpack(">HHHiQIII", record[24:-4])
        self.assertEqual((owner, resource, action, value, boot, version), (node, 1, 1, 0, 1, 2))
        room.light = bool(value)  # Authenticated delivery to the modeled owner.
        self.send(0x34, bytes.fromhex(command_id) + struct.pack(">HiI", 2, 10000 * room.light, 3) + string(""))
        self.assertEqual(self.app["api_get_command"](command_id)["status"], "APPLIED")
        self.assertEqual(self.app["api_resource_state"](resource_id)["value"], 0)

    def test_h01_admission_over_production_m15_callback(self):
        self.gateway()
        queue = self.app["tx_queue"]
        queue.get_nowait()  # Initial block-list reply.
        hello = b"\x01" + struct.pack(">HQQ", 257, 3, 4)
        self.send(0x37, MAC + hello)
        reply = self.app["cobs_decode"](bytes.fromhex(queue.get_nowait()[1])[:-1])
        self.assertEqual((reply[1], reply[8:15]), (0xA3, MAC + b"\x02"))
        transcript = reply[15:55]
        self.assertEqual(reply[55:-4], node_tag(b"C", transcript))
        proof = b"\x03" + transcript + node_tag(b"P", transcript)
        self.send(0x37, MAC + proof)
        grant = self.app["cobs_decode"](bytes.fromhex(queue.get_nowait()[1])[:-1])
        self.assertEqual(grant[8:-4], MAC + b"\x04" + transcript + node_tag(b"G", transcript))
        self.send(0x37, MAC + proof)
        self.assertTrue(queue.empty())
        self.assertEqual(self.app["api_resource_state"]("n257-r1").status_code, 404)

    def test_opt_out_drops_admission_and_preserves_selftest(self):
        self.app["admission"] = None
        self.send(0x37, MAC + b"\x01" + struct.pack(">HQQ", 257, 3, 4))
        self.assertTrue(self.app["tx_queue"].empty())
        self.gateway()
        self.room()
        self.assertEqual(self.command("85").status_code, 202)

    def outbound(self):
        queue = self.app["tx_queue"]
        frames = []
        while not queue.empty():
            frame = self.app["cobs_decode"](bytes.fromhex(queue.get_nowait()[1])[:-1])
            frames.append((frame[1], frame[8:-4]))
        return frames

    def test_signed_admission_and_policy(self):
        self.app["bridge_key"] = BRIDGE_KEY
        self.gateway()
        self.assertEqual(self.outbound(), [
            (0xA0, bytes(5)), (0xA5, bridge_packet(b"policy", bytes(5))),
            (0xA7, bridge_packet(b"scan", struct.pack(">I", 1))),
        ])
        hello = b"\x01" + struct.pack(">HQQ", 257, 3, 4)
        self.send(0x37, MAC + hello)
        self.assertEqual(self.outbound(), [])
        self.send(0x37, bridge_packet(b"admission", MAC + hello))
        [(kind, response)] = self.outbound()
        self.assertEqual(kind, 0xA3)
        self.assertEqual(response, bridge_packet(b"admission", response[:-32]))
        transcript = response[7:47]
        proof = MAC + b"\x03" + transcript + node_tag(b"P", transcript)
        self.send(0x37, bridge_packet(b"admission", proof))
        [grant] = self.outbound()
        self.assertEqual(grant, (0xA3, bridge_packet(b"admission", MAC + b"\x04" + transcript
                                                    + node_tag(b"G", transcript))))
        self.app["api_revoke"](257)
        self.assertIn((0xA5, bridge_packet(b"policy", struct.pack(">IBH", 1, 1, 257))), self.outbound())

    def test_only_distinct_radio_authenticated_failed_proofs_block(self):
        self.app["bridge_key"] = BRIDGE_KEY
        self.app["admission"]._clock = lambda: self.now
        for request in range(1, 4):
            hello = b"\x01" + struct.pack(">HQQ", 257, 3, request)
            self.send(0x37, bridge_packet(b"admission", MAC + hello))
            [(kind, challenge)] = self.outbound()
            self.assertEqual(kind, 0xA3)
            proof = MAC + b"\x03" + challenge[7:47] + bytes(32)
            self.send(0x37, proof)
            self.assertEqual(self.app["registry"]["strikes"].get("257", {}).get("count", 0), request - 1)
            for _ in range(2):
                self.send(0x37, bridge_packet(b"admission", proof))
            self.assertEqual(self.app["registry"]["strikes"]["257"]["count"], request)
            self.assertEqual(257 in self.app["registry"]["blocked"], request == 3)
            if request < 3:
                item, = self.app["api_health"]()["pending_joins"]
                retry = Request({"review": item["review"], "approve": True})
                self.assertTrue(asyncio.run(self.app["api_review_join"](retry))["retry_approved"])
                self.outbound()
            self.now += 31
        self.assertIn((0xA5, bridge_packet(b"policy", struct.pack(">IBH", 1, 1, 257))), self.outbound())
        self.app["load_registry"]()
        self.assertIn(257, self.app["registry"]["blocked"])
        asyncio.run(self.app["api_approve"](257, Request({"label": "Room A"})))
        self.assertNotIn(257, self.app["registry"]["blocked"])
        self.assertNotIn("257", self.app["registry"]["strikes"])

    def test_production_telemetry_checks_authentication_boot_and_freshness(self):
        self.app["bridge_key"] = BRIDGE_KEY
        self.gateway()
        reading = struct.pack(">HQIBBihH", 259, 6, 1, 1, 3, 2342, 5123, 1297)
        self.send(0x38, reading)
        self.send(0x38, bridge_packet(b"history", reading))
        self.send(0x30, struct.pack(">HQI", 259, 6, 1) + string("Forged") + string("fixture"))
        state = self.app["api_resource_state"]
        self.assertEqual(state("n259-r1").status_code, 404)
        self.send(0x38, bridge_packet(b"telemetry", reading))
        self.assertEqual([state(f"n259-r{n}")["value"] for n in range(1, 4)], [2342, 5123, 1297])
        self.now += 4
        self.send(0x38, bridge_packet(b"telemetry", reading))
        self.assertEqual(self.app["api_rooms"]()["rooms"][0]["connection"], "suspect")
        self.send(0x38, bridge_packet(b"telemetry", struct.pack(">HQIB", 259, 6, 2, 3)))
        self.assertEqual(self.app["api_rooms"]()["rooms"][0]["connection"], "online")
        self.assertEqual(state("n259-r1")["age_ms"], 4000)
        self.send(0x38, bridge_packet(b"telemetry", struct.pack(">HQIB", 259, 7, 0, 3)))
        self.send(0x38, bridge_packet(b"telemetry", reading))
        self.assertEqual(state("n259-r1")["quality"], "UNSYNCED")
        self.assertEqual(self.app["link"]["telemetry_replayed"], 2)
        self.app["api_revoke"](259)
        self.send(0x38, bridge_packet(b"telemetry", struct.pack(">HQIB", 259, 7, 1, 3)))
        self.assertEqual(state("n259-r1").status_code, 404)

    def test_snapshot_follows_accepted_uart_readings(self):
        self.app["bridge_key"] = BRIDGE_KEY
        self.gateway()
        snapshot = self.app["api_snapshot"]

        def send_reading(sequence, temperature, purpose=b"telemetry"):
            payload = struct.pack(">HQIBBihH", 259, 6, sequence, 1, 1, temperature, 0, 1297)
            self.send(0x38, bridge_packet(purpose, payload))

        def temperature():
            return next(resource for room in snapshot()["rooms"]
                        for resource in room["resources"] if resource["resource_id"] == "n259-r1")

        self.assertEqual(snapshot()["rooms"], [])
        send_reading(1, 2342)
        self.assertEqual((temperature()["value"], temperature()["state_version"]), (2342, 1))
        send_reading(2, 2450, purpose=b"history")
        send_reading(1, 9999)
        self.assertEqual((temperature()["value"], temperature()["state_version"]), (2342, 1))
        send_reading(2, 2450)
        self.assertEqual((temperature()["value"], temperature()["state_version"]), (2450, 2))

    def test_production_light_requires_signed_gateway_clock_and_owner_result(self):
        self.app["bridge_key"] = BRIDGE_KEY
        self.gateway()
        reading = struct.pack(">HQIBBHII", 257, 6, 1, 2, 0, 15, 1, 1)
        self.send(0x38, bridge_packet(b"telemetry", reading))
        payload = {"command_id": "86" * 16, "resource_id": "n257-r1", "action": "SET",
                   "value": 10000, "expected_owner_boot_id": 6, "expected_state_version": 1,
                   "ttl_ms": 1000}

        def command():
            return asyncio.run(self.app["api_post_command"](Request(payload)))

        self.assertEqual(command().status_code, 503)
        status = struct.pack(">IQBIIIIII", 3000, 7, 1, 0, 0, 0, 0, 0, 0) + string("production")
        self.send(0x3A, bridge_packet(b"status", status))
        self.outbound()
        self.now += 0.25
        self.assertEqual(command().status_code, 202)
        command_id = bytes.fromhex(payload["command_id"])
        wire_command = command_id + struct.pack(">HHHiQIIIQI", 257, 1, 1, 10000, 6, 1, 0, 1000, 7, 4250)
        self.assertEqual(self.outbound(), [(0xA6, bridge_packet(b"command", wire_command))])
        result = command_id + struct.pack(">HiI", 2, 10000, 2) + string("")
        self.send(0x34, result)
        self.send(0x3B, bridge_packet(b"result", struct.pack(">HQ", 258, 6) + result))
        self.assertEqual(self.app["api_get_command"](payload["command_id"])["status"], "QUEUED")
        self.send(0x3B, bridge_packet(b"result", struct.pack(">HQ", 257, 6) + result))
        self.assertEqual(self.app["api_get_command"](payload["command_id"])["status"], "APPLIED")
        self.assertEqual(self.app["api_resource_state"]("n257-r1")["value"], 10000)

    def test_production_history_commit_retry_conflict_and_no_action(self):
        self.app["bridge_key"] = BRIDGE_KEY
        identity = struct.pack(">HQI", 257, 6, 0)
        event = struct.pack(">BIBBi", 2, 8403, 1, 2, 10000)
        queue = self.app["history_queue"]
        self.send(0x39, identity + event)
        self.assertTrue(queue.empty())
        for body in [event, event, event[:-1] + b"\x11"]:
            self.send(0x39, bridge_packet(b"history", identity + body))
            self.assertEqual(self.outbound(), [])
            self.app["commit_history_batch"]([queue.get_nowait()])
            expected = [(0xA4, bridge_packet(b"storage", identity))] if body == event else []
            self.assertEqual(self.outbound(), expected)
        with closing(sqlite3.connect(self.app["HISTORY_FILE"])) as db:
            self.assertEqual(db.execute("SELECT node, boot, sequence, payload FROM bridge_history").fetchall(),
                             [(257, "6", 0, event)])
        self.assertEqual(self.app["api_rooms"]()["rooms"], [])

    def test_batched_history_ack_after_commit_only(self):
        self.app["bridge_key"] = BRIDGE_KEY
        batch = [((257, "1", n), bytes([n])) for n in range(16)]
        with patch("sqlite3.connect", side_effect=sqlite3.OperationalError):
            self.app["commit_history_batch"](batch)
        self.assertFalse(self.outbound())
        self.app["commit_history_batch"](batch)
        self.assertEqual(len(self.outbound()), 16)
        self.app["commit_history_batch"]([(batch[0][0], b"conflict"), batch[1]])
        self.assertEqual(self.outbound(), [(0xA4, bridge_packet(b"storage", struct.pack(">HQI", 257, 1, 1)))])

    def test_production_window_requires_exact_channel_count_and_length(self):
        self.app["bridge_key"] = BRIDGE_KEY
        identity = struct.pack(">HQI", 259, 6, 1)
        channels = struct.pack(">qiiiBB", 5200, 2500, 2700, 2700, 2, 1) * 3
        window = struct.pack(">BIB", 1, 10000, 3) + channels
        self.send(0x39, bridge_packet(b"history", identity + window[:-1]))
        self.assertTrue(self.app["history_queue"].empty())
        self.send(0x39, bridge_packet(b"history", identity + window))
        self.app["commit_history_batch"]([self.app["history_queue"].get_nowait()])
        self.assertEqual(self.outbound(), [(0xA4, bridge_packet(b"storage", identity))])


if __name__ == "__main__":
    unittest.main()

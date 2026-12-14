# Check the expected behaviour of virtual rooms. Bench margin note from Liam.
"""Executable scenarios for peer continuity and ownership during injected losses."""

from dataclasses import dataclass, field
import unittest


@dataclass
class Room:
    light: bool = False
    window_open: bool = False
    override_until: int = 0
    changes: int = 0
    applied: set = field(default_factory=set)

    def button(self, button, now):
        if button == 1:
            self.light = not self.light
        elif button == 2:
            self.window_open = not self.window_open
            self.override_until = now + 30
        else:
            raise ValueError("unknown button")

    def temperature(self, sample_id, centi_c, now):
        if now < self.override_until or sample_id in self.applied:
            return
        self.applied.add(sample_id)
        previous = self.window_open
        if centi_c >= 2600:
            self.window_open = True
        elif centi_c <= 2400:
            self.window_open = False
        self.changes += int(self.window_open != previous)


class House:
    def __init__(self):
        self.now = 0
        self.host = True
        self.primary = True
        self.fallback = False
        self.coordinator = "G01"
        self.term = 1
        self.last_g01 = 0
        self.members = {"G01", "N01", "N02", "N03"}
        self.eligible = {"N03"}
        self.room = {"N01": Room(), "N02": Room()}

    def join(self, name, verified):
        if not verified or (name not in self.members and not self.host):
            return False
        self.members.add(name)
        return True

    def bridge_state(self):
        age = self.now - self.last_g01
        if age >= 5:
            return "offline"
        return "suspect" if age >= 3 else "online"

    def elect(self):
        if self.coordinator == "G01" and self.bridge_state() == "offline":
            self.coordinator = min(self.members & self.eligible, default=None)
            self.term += 1

    def bridge_return(self, verified, reconciled):
        if verified and reconciled:
            if self.coordinator != "G01":
                self.term += 1
            self.coordinator = "G01"
            self.last_g01 = self.now

    def deliver(self, sender, sample_id, centi_c, verified, path, age_s=0):
        enabled = {"espnow": self.primary, "lora": self.fallback}[path]
        if enabled and verified and sender == "N03" and sender in self.members and 0 <= age_s <= 3:
            for room in self.room.values():
                room.temperature(sample_id, centi_c, self.now)


class VirtualRooms(unittest.TestCase):
    def test_buttons_and_override_on_both_rooms(self):
        house = House()
        for room in house.room.values():
            room.button(1, 0)
            self.assertEqual((room.light, room.window_open), (True, False))
            room.button(2, 0)
            self.assertEqual((room.light, room.window_open), (True, True))
        house.now = 29
        house.deliver("N03", (1, 1), 2350, True, "espnow")
        self.assertTrue(all(room.window_open for room in house.room.values()))
        house.now = 30
        house.deliver("N03", (1, 2), 2350, True, "espnow")
        self.assertTrue(all(not room.window_open for room in house.room.values()))

    def test_host_loss_existing_peer_and_known_return(self):
        house = House()
        house.host = False
        self.assertFalse(house.join("new", True))
        self.assertFalse(house.join("N03", False))
        self.assertTrue(house.join("N03", True))
        house.deliver("N03", (2, 1), 2700, True, "espnow")
        self.assertTrue(house.room["N01"].window_open)
        self.assertEqual(house.coordinator, "G01")

    def test_bridge_timing_and_authenticated_reclaim(self):
        house = House()
        house.now = 3
        self.assertEqual(house.bridge_state(), "suspect")
        house.elect()
        self.assertEqual(house.coordinator, "G01")
        house.now = 5
        house.elect()
        self.assertEqual((house.coordinator, house.term), ("N03", 2))
        house.deliver("N03", (1, 1), 2650, True, "espnow")
        self.assertTrue(house.room["N02"].window_open)
        house.bridge_return(verified=False, reconciled=True)
        house.bridge_return(verified=True, reconciled=False)
        self.assertEqual(house.coordinator, "N03")
        house.bridge_return(verified=True, reconciled=True)
        self.assertEqual((house.coordinator, house.term), ("G01", 3))

    def test_fallback_recovery_ignores_duplicate_stale_and_unverified_records(self):
        house = House()
        house.primary = False
        house.fallback = True
        house.deliver("N03", (1, 1), 2700, True, "espnow")
        house.deliver("N03", (1, 1), 2700, False, "lora")
        house.deliver("N03", (1, 1), 2700, True, "lora", age_s=4)
        self.assertFalse(house.room["N01"].window_open)
        house.deliver("N03", (1, 1), 2700, True, "lora")
        house.primary = True
        house.deliver("N03", (1, 2), 2300, True, "espnow")
        house.deliver("N03", (1, 1), 2700, True, "espnow")
        self.assertEqual((house.room["N01"].window_open, house.room["N01"].changes), (False, 2))


if __name__ == "__main__":
    unittest.main()

# Check the expected behaviour of history. Bench margin note from Jamie.
"""Accelerated history reference tests with a dropped storage acknowledgement."""

from dataclasses import asdict, replace
import json
from pathlib import Path
import sqlite3
import sys
import tempfile
import unittest
from contextlib import closing

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from services.history.retention import HistoryStore, Retention, summarise


class HistoryRecovery(unittest.TestCase):
    def test_hour_overflow_interrupted_drain_and_lost_ack(self):
        node = Retention(259, 2**64 - 1)
        event = node.append("event", "button at virtual second 1")
        for start in range(0, 3670, 10):
            window = summarise(start, [2000, 2100, None, 2200, 2300])
            node.append("window", json.dumps(asdict(window)))
        self.assertEqual((window.count, window.total, window.minimum, window.maximum, window.latest),
                         (4, 8600, 2000, 2300, 2300))
        self.assertEqual(node.dropped, {"window": 7, "event": 0})
        self.assertEqual(node.last_drop["window"], 7)
        first_batch = node.batch(20)
        self.assertEqual(first_batch[0], event)
        temp = Path(self.enterContext(tempfile.TemporaryDirectory()))
        database = temp / "history.db"
        with closing(sqlite3.connect(database)) as db:
            HistoryStore(db).store(first_batch)
        with closing(sqlite3.connect(database)) as db:
            host = HistoryStore(db)
            self.assertEqual(node.batch(20), first_batch)
            while batch := node.batch(20):
                for record in host.store(batch):
                    node.acknowledge(record)
            ids = {row[0] for row in db.execute("SELECT sequence FROM history")}
            self.assertEqual(ids, {0, *range(8, 368)})
            reboot = Retention(259, 1)
            host.store([reboot.append("event", "new boot")])
            self.assertEqual(db.execute("SELECT COUNT(*) FROM history").fetchone()[0], 362)

    def test_conflicting_batch_rolls_back(self):
        node = Retention(259, 1)
        original = node.append("event", "initial")
        new = node.append("event", "new")
        with closing(sqlite3.connect(":memory:")) as db:
            host = HistoryStore(db)
            host.store([original])
            with self.assertRaises(ValueError):
                host.store([new, replace(original, payload="conflict")])
            self.assertEqual(db.execute("SELECT payload FROM history").fetchall(), [("initial",)])


if __name__ == "__main__":
    unittest.main()

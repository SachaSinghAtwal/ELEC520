# Preserve time-series records across retries and storage handoffs. Bench margin note from Liam.
"""Reference implementation of bounded node history and idempotent host storage."""

from collections import OrderedDict
from dataclasses import dataclass
import sqlite3


@dataclass(frozen=True)
class Window:
    start_s: int
    count: int
    total: int
    minimum: int | None
    maximum: int | None
    latest: int | None


@dataclass(frozen=True)
class Record:
    node: int
    boot: int
    sequence: int
    kind: str
    payload: str


class Retention:
    def __init__(self, node, boot, windows=360, events=64):
        if windows < 1 or events < 1:
            raise ValueError("positive capacities required")
        self.node = node
        self.boot = boot
        self.limits = {"window": windows, "event": events}
        self.pending = {"window": OrderedDict(), "event": OrderedDict()}
        self.next_sequence = 0
        self.dropped = {"window": 0, "event": 0}
        self.last_drop = {"window": None, "event": None}

    def append(self, kind, payload):
        queue = self.pending[kind]
        record = Record(self.node, self.boot, self.next_sequence, kind, payload)
        self.next_sequence += 1
        if len(queue) == self.limits[kind]:
            sequence, _ = queue.popitem(last=False)
            self.dropped[kind] += 1
            self.last_drop[kind] = sequence
        queue[record.sequence] = record
        return record

    def batch(self, limit):
        if limit < 1:
            raise ValueError("positive batch limit required")
        records = [record for queue in self.pending.values() for record in queue.values()]
        return sorted(records, key=lambda record: record.sequence)[:limit]

    def acknowledge(self, record):
        queue = self.pending.get(record.kind, {})
        if queue.get(record.sequence) == record:
            del queue[record.sequence]


def summarise(start_s, samples):
    """Summarise a window of unique, time-ordered samples. None denotes missing."""
    values = [sample for sample in samples if sample is not None]
    return Window(start_s, len(values), sum(values), min(values, default=None),
                  max(values, default=None), values[-1] if values else None)


class HistoryStore:
    def __init__(self, database):
        self.db: sqlite3.Connection = database
        with self.db:
            self.db.execute("""
                CREATE TABLE IF NOT EXISTS history (
                    node INTEGER NOT NULL, boot TEXT NOT NULL, sequence INTEGER NOT NULL,
                    kind TEXT NOT NULL, payload TEXT NOT NULL,
                    PRIMARY KEY(node, boot, sequence)
                )
            """)

    def store(self, records):
        records = list(records)
        with self.db:
            for record in records:
                key = (record.node, str(record.boot), record.sequence)
                self.db.execute("""
                    INSERT INTO history VALUES (?, ?, ?, ?, ?)
                    ON CONFLICT(node, boot, sequence) DO NOTHING
                """, (*key, record.kind, record.payload))
                stored = self.db.execute(
                    "SELECT kind, payload FROM history WHERE node=? AND boot=? AND sequence=?", key
                ).fetchone()
                if tuple(stored) != (record.kind, record.payload):
                    raise ValueError("history identity reused with different content")
        return records

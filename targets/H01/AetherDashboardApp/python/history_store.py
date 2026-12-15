# Preserve time-series records across retries and storage handoffs. Bench margin note from Hayden.
"""Validate and durably store authenticated production history records."""

from contextlib import closing
import sqlite3
import struct


IDENTITY = struct.Struct(">HQI")
WINDOW_HEADER = struct.Struct(">BIB")
CHANNEL = struct.Struct(">qiiiBB")
EVENT = struct.Struct(">BIBBi")


def decode_history(payload, channel_count):
    if len(payload) < IDENTITY.size + WINDOW_HEADER.size:
        raise ValueError("history record too short")
    node, boot, sequence = IDENTITY.unpack_from(payload)
    if not boot:
        raise ValueError("invalid history identity")
    body = payload[IDENTITY.size:]
    if body[0] == 1:
        _, _, channels = WINDOW_HEADER.unpack_from(body)
        if channels != channel_count or len(body) != WINDOW_HEADER.size + channels * CHANNEL.size:
            raise ValueError("invalid history window size")
        for total, minimum, maximum, latest, count, valid in CHANNEL.iter_unpack(body[WINDOW_HEADER.size:]):
            if (valid > 1 or (valid and not count) or (count and not minimum <= latest <= maximum)
                    or not minimum * count <= total <= maximum * count
                    or (not count and (minimum or maximum or latest))):
                raise ValueError("invalid history aggregate")
    elif body[0] == 2:
        if len(body) != EVENT.size:
            raise ValueError("invalid history event size")
    else:
        raise ValueError("unsupported history kind")
    return (node, str(boot), sequence), body


def store_batch(path, records):
    """Return identities only after commit. Reject conflicting retries individually."""
    accepted = []
    with closing(sqlite3.connect(path, timeout=0.2)) as db, db:
        db.execute("PRAGMA synchronous = FULL")
        db.execute("""
            CREATE TABLE IF NOT EXISTS bridge_history (
                node INTEGER NOT NULL, boot TEXT NOT NULL, sequence INTEGER NOT NULL,
                payload BLOB NOT NULL, PRIMARY KEY(node, boot, sequence)
            )
        """)
        for key, body in records:
            inserted = db.execute("""
                INSERT INTO bridge_history VALUES (?, ?, ?, ?)
                ON CONFLICT (node, boot, sequence) DO NOTHING
            """, (*key, body))
            if not inserted.rowcount:
                stored = db.execute("SELECT payload FROM bridge_history WHERE node=? AND boot=? AND sequence=?",
                                    key).fetchone()
                if stored != (body,):
                    continue
            accepted.append(key)
    return accepted


def store_history(path, key, body):
    if not store_batch(path, [(key, body)]):
        raise ValueError("history identity reused with different bytes")

"""Persistent LAN notification feed, committed with the originating history row."""
import sqlite3
from uuid import uuid4


def initialize(conn: sqlite3.Connection):
    conn.execute("""CREATE TABLE IF NOT EXISTS mobile_events (
        id INTEGER PRIMARY KEY AUTOINCREMENT, timestamp TEXT NOT NULL,
        kind TEXT NOT NULL, water_percent INTEGER NOT NULL,
        soil_percent INTEGER, stage TEXT, water_alert INTEGER NOT NULL)""")
    conn.execute("""CREATE TABLE IF NOT EXISTS mobile_monitor (
        id INTEGER PRIMARY KEY CHECK(id = 1), generation TEXT NOT NULL,
        water_state TEXT NOT NULL, last_alert_id INTEGER)""")
    conn.execute("INSERT OR IGNORE INTO mobile_monitor VALUES (1, ?, 'unknown', NULL)",
                 (uuid4().hex,))


def record_sample(conn: sqlite3.Connection, record: dict, kind: str):
    pct = int(record["water_percent"])
    valid = 0 <= pct <= 100 and record.get("water_distance_cm", -1) >= 0
    state = ("low" if pct <= 15 or record.get("water_low") else "ok") if valid else "unknown"
    previous = conn.execute("SELECT water_state FROM mobile_monitor WHERE id=1").fetchone()[0]
    offline = kind == "synced_report"
    alert = not offline and state == "low" and previous != "low"
    event_id = None
    if alert or kind in ("report", "synced_report"):
        event_id = conn.execute(
            """INSERT INTO mobile_events
            (timestamp,kind,water_percent,soil_percent,stage,water_alert)
            VALUES (?,?,?,?,?,?)""",
            (record["timestamp"], kind, pct if valid else -1, record.get("soil_percent"),
             record.get("stage"), int(alert)),
        ).lastrowid
    if not offline and state != "unknown" and state != previous:
        conn.execute("UPDATE mobile_monitor SET water_state=?, last_alert_id=? WHERE id=1",
                     (state, event_id if alert else None))


def get_events(conn: sqlite3.Connection, after: int | None, generation: str):
    # The cursor and the bootstrap alert must describe the same database snapshot.
    conn.execute("BEGIN")
    monitor = conn.execute("SELECT * FROM mobile_monitor WHERE id=1").fetchone()
    latest = conn.execute("SELECT COALESCE(MAX(id), 0) FROM mobile_events").fetchone()[0]
    bootstrap = after is None or generation != monitor["generation"] or after > latest
    if bootstrap:
        rows = conn.execute("SELECT * FROM mobile_events WHERE id=?", (monitor["last_alert_id"],))
    else:
        rows = conn.execute("SELECT * FROM mobile_events WHERE id>? ORDER BY id LIMIT 100", (after,))
    items = [dict(row) for row in rows]
    cursor = latest if bootstrap else (items[-1]["id"] if items else after)
    return {"generation": monitor["generation"], "active_alert_id": monitor["last_alert_id"],
            "cursor": cursor, "items": items,
            "bootstrap": bootstrap, "has_more": cursor < latest}

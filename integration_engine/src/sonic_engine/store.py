"""SQLite store: everything the engine keeps.

Data flows through these tables:

  samples   every value the gateway sent, keyed <xiao serial>/<type>/<t>, so a
            value resent in any batch is stored once. dt_ms: the series
            interval it came in (NULL for a single value).
  traces    the live trace: consecutive samples of a series, as sent (no
            averaging), in chunks of up to trace_max_points, forwarded as soon
            as they arrive (patient assigned). Same delivery states as readings
            (no "held": a trace is only made once its patient is known).
  readings  the summary: one per <serial>/<type>/<window start>,
            the median of that window's samples, with its delivery state:
              held     no patient is assigned to the device for that time
              pending  waiting to be sent (or retried at next_try_ms)
              sent     the hospital has it (remote_id)
              failed   the hospital rejected it permanently (last_error)
  batches   batch_ids already accepted, so a resent batch changes nothing.
  wearable_certs  each XIAO's certificate (DER), as a gateway forwarded it
            after the XIAO's handshake, checked against the wearable CA.
  held      signed observations whose XIAO's certificate hasn't arrived yet;
            checked and stored once it does, dropped after a while.

Device -> patient assignments live here too (never in firmware), and the
hospital encounter each patient's readings are filed under.

Each thread gets its own connection; writes use BEGIN IMMEDIATE so the
API threads and the forwarder thread don't trip over each other.
"""

import json
import sqlite3
import statistics
import threading
from collections import defaultdict
from collections.abc import Iterator
from contextlib import contextmanager
from dataclasses import dataclass
from pathlib import Path

from .registry import TYPES

SCHEMA = """
CREATE TABLE IF NOT EXISTS batches (
    batch_id       TEXT PRIMARY KEY,
    gateway_serial TEXT NOT NULL,
    received_ms    INTEGER NOT NULL,
    observations   INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS devices (
    serial         TEXT PRIMARY KEY,
    fw             TEXT,
    gateway_serial TEXT NOT NULL,
    first_seen_ms  INTEGER NOT NULL,
    last_seen_ms   INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS assignments (
    id            INTEGER PRIMARY KEY,
    device_serial TEXT NOT NULL,
    patient_id    TEXT NOT NULL,
    start_ms      INTEGER NOT NULL,
    end_ms        INTEGER
);
CREATE TABLE IF NOT EXISTS samples (
    key           TEXT PRIMARY KEY,
    device_serial TEXT NOT NULL,
    type          TEXT NOT NULL,
    t_ms          INTEGER NOT NULL,
    value         REAL NOT NULL,
    forward       INTEGER NOT NULL,
    reading_key   TEXT,
    dt_ms         INTEGER,
    trace_key     TEXT,
    simulated     INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE IF NOT EXISTS traces (
    key           TEXT PRIMARY KEY,
    device_serial TEXT NOT NULL,
    type          TEXT NOT NULL,
    t0_ms         INTEGER NOT NULL,
    dt_ms         INTEGER NOT NULL,
    data          TEXT NOT NULL,
    simulated     INTEGER NOT NULL DEFAULT 0,
    patient_id    TEXT NOT NULL,
    state         TEXT NOT NULL,
    attempts      INTEGER NOT NULL DEFAULT 0,
    next_try_ms   INTEGER NOT NULL DEFAULT 0,
    remote_id     TEXT,
    last_error    TEXT,
    sent_ms       INTEGER
);
CREATE INDEX IF NOT EXISTS traces_due ON traces (state, next_try_ms);
CREATE INDEX IF NOT EXISTS samples_open ON samples (forward, reading_key);
CREATE INDEX IF NOT EXISTS samples_untraced ON samples (forward, trace_key);
CREATE INDEX IF NOT EXISTS samples_latest ON samples (device_serial, type, t_ms);
CREATE TABLE IF NOT EXISTS readings (
    key           TEXT PRIMARY KEY,
    device_serial TEXT NOT NULL,
    type          TEXT NOT NULL,
    t_ms          INTEGER NOT NULL,
    value         REAL NOT NULL,
    samples       INTEGER NOT NULL,
    simulated     INTEGER NOT NULL DEFAULT 0,
    patient_id    TEXT,
    state         TEXT NOT NULL,
    attempts      INTEGER NOT NULL DEFAULT 0,
    next_try_ms   INTEGER NOT NULL DEFAULT 0,
    remote_id     TEXT,
    last_error    TEXT,
    sent_ms       INTEGER
);
CREATE INDEX IF NOT EXISTS readings_due ON readings (state, next_try_ms);
CREATE TABLE IF NOT EXISTS wearable_certs (
    serial         TEXT PRIMARY KEY,
    der            BLOB NOT NULL,
    gateway_serial TEXT NOT NULL,
    received_ms    INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS held (
    id            INTEGER PRIMARY KEY,
    device_serial TEXT NOT NULL,
    obs           TEXT NOT NULL,
    received_ms   INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS held_device ON held (device_serial);
CREATE TABLE IF NOT EXISTS encounters (
    patient_id   TEXT NOT NULL,
    day          TEXT NOT NULL,
    encounter_id TEXT NOT NULL,
    PRIMARY KEY (patient_id, day)
);
"""


@dataclass(frozen=True)
class Sample:
    device_serial: str
    type: str
    t_ms: int
    value: float
    forward: bool
    dt_ms: int | None = None  # series interval; None for a single value
    simulated: bool = False   # made up by the wearable's simulator, not measured

    @property
    def key(self) -> str:
        return f"{self.device_serial}/{self.type}/{self.t_ms}"


@dataclass(frozen=True)
class Reading:
    key: str
    device_serial: str
    type: str
    t_ms: int
    value: float
    samples: int
    patient_id: str | None
    state: str
    attempts: int
    simulated: bool = False


@dataclass(frozen=True)
class Trace:
    key: str
    device_serial: str
    type: str
    t0_ms: int
    dt_ms: int
    values: tuple[float | None, ...]
    patient_id: str
    attempts: int
    simulated: bool = False


@dataclass(frozen=True)
class IngestResult:
    new_batch: bool
    accepted: int
    duplicates: int


class Store:
    def __init__(self, path: Path | str):
        self.path = str(path)
        self._local = threading.local()
        conn = self._conn()
        conn.execute("PRAGMA journal_mode=WAL")
        # Databases from before the live trace: add its sample columns first
        cols = {r["name"] for r in conn.execute("PRAGMA table_info(samples)")}
        if cols and "dt_ms" not in cols:
            conn.execute("ALTER TABLE samples ADD COLUMN dt_ms INTEGER")
            conn.execute("ALTER TABLE samples ADD COLUMN trace_key TEXT")
        # ... and from before simulated readings were marked
        for table in ("samples", "readings", "traces"):
            cols = {r["name"] for r in conn.execute(f"PRAGMA table_info({table})")}
            if cols and "simulated" not in cols:
                conn.execute(f"ALTER TABLE {table} ADD COLUMN simulated INTEGER NOT NULL DEFAULT 0")
        conn.executescript(SCHEMA)

    def _conn(self) -> sqlite3.Connection:
        conn = getattr(self._local, "conn", None)
        if conn is None:
            conn = sqlite3.connect(self.path, timeout=10, isolation_level=None)
            conn.row_factory = sqlite3.Row
            self._local.conn = conn
        return conn

    @contextmanager
    def _tx(self) -> Iterator[sqlite3.Connection]:
        conn = self._conn()
        conn.execute("BEGIN IMMEDIATE")
        try:
            yield conn
        except BaseException:
            conn.execute("ROLLBACK")
            raise
        conn.execute("COMMIT")

    # --- ingest ---------------------------------------------------------

    def ingest(
        self,
        batch_id: str,
        gateway_serial: str,
        devices: list[tuple[str, str | None]],
        samples: list[Sample],
        observations: int,
        now_ms: int,
        held: list[tuple[str, dict]] = (),
    ) -> IngestResult:
        """Store one batch atomically. A batch_id seen before changes nothing.
        held: (serial, observation) to keep until the XIAO's certificate arrives."""
        with self._tx() as c:
            cur = c.execute(
                "INSERT OR IGNORE INTO batches VALUES (?, ?, ?, ?)",
                (batch_id, gateway_serial, now_ms, observations),
            )
            if cur.rowcount == 0:
                return IngestResult(False, 0, len(samples))
            for serial, fw in devices:
                c.execute(
                    """INSERT INTO devices VALUES (?, ?, ?, ?, ?)
                       ON CONFLICT (serial) DO UPDATE SET
                         fw = COALESCE(excluded.fw, devices.fw),
                         gateway_serial = excluded.gateway_serial,
                         last_seen_ms = excluded.last_seen_ms""",
                    (serial, fw, gateway_serial, now_ms, now_ms),
                )
            c.executemany(
                "INSERT INTO held (device_serial, obs, received_ms) VALUES (?, ?, ?)",
                [(serial, json.dumps(obs), now_ms) for serial, obs in held],
            )
            before = c.total_changes
            c.executemany(
                "INSERT OR IGNORE INTO samples"
                " (key, device_serial, type, t_ms, value, forward, dt_ms, simulated)"
                " VALUES (?, ?, ?, ?, ?, ?, ?, ?)",
                [
                    (s.key, s.device_serial, s.type, s.t_ms, s.value, int(s.forward), s.dt_ms,
                     int(s.simulated))
                    for s in samples
                ],
            )
            accepted = c.total_changes - before
            return IngestResult(True, accepted, len(samples) - accepted)

    # --- wearable certificates and held observations --------------------

    def wearable_cert(self, serial: str) -> bytes | None:
        row = self._conn().execute(
            "SELECT der FROM wearable_certs WHERE serial = ?", (serial,)
        ).fetchone()
        return bytes(row["der"]) if row else None

    def put_wearable_cert(self, serial: str, der: bytes, gateway_serial: str, now_ms: int) -> bool:
        """Store (or replace) a checked certificate. True if it is new or changed."""
        with self._tx() as c:
            old = c.execute("SELECT der FROM wearable_certs WHERE serial = ?", (serial,)).fetchone()
            if old is not None and bytes(old["der"]) == der:
                return False
            c.execute(
                "INSERT OR REPLACE INTO wearable_certs VALUES (?, ?, ?, ?)",
                (serial, der, gateway_serial, now_ms),
            )
            return True

    def take_held(self, serial: str) -> list[dict]:
        """Remove and return the observations held for this XIAO."""
        with self._tx() as c:
            rows = c.execute(
                "SELECT id, obs FROM held WHERE device_serial = ? ORDER BY id", (serial,)
            ).fetchall()
            c.execute("DELETE FROM held WHERE device_serial = ?", (serial,))
            return [json.loads(r["obs"]) for r in rows]

    def expire_held(self, before_ms: int) -> int:
        with self._tx() as c:
            return c.execute("DELETE FROM held WHERE received_ms < ?", (before_ms,)).rowcount

    def held_count(self) -> int:
        return self._conn().execute("SELECT COUNT(*) FROM held").fetchone()[0]

    # --- windows -> readings -------------------------------------------

    def close_windows(self, now_ms: int, interval_ms: int, grace_ms: int) -> int:
        """Turn samples whose window has ended (plus grace) into readings.

        A sample arriving after its window's reading was made is attached to
        that reading without changing it. Simulated and measured samples never
        share a reading: a window with both makes one of each. For a type whose 0 means "nothing
        detected" (MeasurementType.zero_not_summarized) the 0s are left out of
        the median, and a window of only 0s makes no reading.
        """
        with self._tx() as c:
            rows = c.execute(
                "SELECT key, device_serial, type, t_ms, value, simulated FROM samples"
                " WHERE forward = 1 AND reading_key IS NULL"
            ).fetchall()
            groups: dict[tuple[str, str, int, int], list[sqlite3.Row]] = defaultdict(list)
            for r in rows:
                start = r["t_ms"] - r["t_ms"] % interval_ms if interval_ms > 0 else r["t_ms"]
                if start + interval_ms + grace_ms <= now_ms:
                    groups[(r["device_serial"], r["type"], start, r["simulated"])].append(r)
            made = 0
            for (serial, type_name, start, simulated), group in groups.items():
                key = f"{serial}/{type_name}/{start}" + ("/simulated" if simulated else "")
                mtype = TYPES.get(type_name)
                summarized = group
                if mtype is not None and mtype.zero_not_summarized:
                    summarized = [r for r in group if r["value"] != 0]
                if not summarized:
                    # Nothing detected all window: no reading, but the samples
                    # are done (a later non-zero sample still makes one)
                    c.executemany(
                        "UPDATE samples SET reading_key = ? WHERE key = ?",
                        [(key, r["key"]) for r in group],
                    )
                    continue
                patient = self._patient_at(c, serial, start)
                cur = c.execute(
                    "INSERT OR IGNORE INTO readings"
                    " (key, device_serial, type, t_ms, value, samples, simulated, patient_id, state)"
                    " VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)",
                    (
                        key,
                        serial,
                        type_name,
                        start,
                        statistics.median(r["value"] for r in summarized),
                        len(summarized),
                        simulated,
                        patient,
                        "pending" if patient else "held",
                    ),
                )
                made += cur.rowcount
                c.executemany(
                    "UPDATE samples SET reading_key = ? WHERE key = ?",
                    [(key, r["key"]) for r in group],
                )
            return made

    # --- samples -> traces (live) -----------------------------------------

    def make_traces(self, max_points: int) -> int:
        """Turn untraced series samples of assigned devices into trace chunks.

        A chunk is consecutive slots of one device, type, interval and patient,
        all simulated or all measured, up to max_points long; a slot without a
        sample is None. Samples of a
        device with no patient at their time stay untraced until it gets one.
        """
        made = 0
        with self._tx() as c:
            rows = c.execute(
                "SELECT key, device_serial, type, t_ms, value, dt_ms, simulated FROM samples"
                " WHERE forward = 1 AND trace_key IS NULL AND dt_ms IS NOT NULL"
                " ORDER BY device_serial, type, t_ms"
            ).fetchall()
            assignments: dict[str, list[sqlite3.Row]] = {}
            chunk: dict | None = None

            def patient_at(serial: str, t: int) -> str | None:
                if serial not in assignments:
                    assignments[serial] = c.execute(
                        "SELECT patient_id, start_ms, end_ms FROM assignments"
                        " WHERE device_serial = ? ORDER BY start_ms DESC",
                        (serial,),
                    ).fetchall()
                for a in assignments[serial]:
                    if a["start_ms"] <= t and (a["end_ms"] is None or t < a["end_ms"]):
                        return a["patient_id"]
                return None

            def flush() -> None:
                nonlocal made
                if chunk is None:
                    return
                values: list[float | None] = [None] * (max(chunk["slots"]) + 1)
                for slot, v in chunk["slots"].items():
                    values[slot] = v
                key = f'{chunk["serial"]}/{chunk["type"]}/trace/{chunk["t0"]}'
                made += c.execute(
                    "INSERT OR IGNORE INTO traces"
                    " (key, device_serial, type, t0_ms, dt_ms, data, simulated, patient_id, state)"
                    " VALUES (?, ?, ?, ?, ?, ?, ?, ?, 'pending')",
                    (key, chunk["serial"], chunk["type"], chunk["t0"], chunk["dt"],
                     json.dumps(values), chunk["simulated"], chunk["patient"]),
                ).rowcount
                c.executemany(
                    "UPDATE samples SET trace_key = ? WHERE key = ?",
                    [(key, k) for k in chunk["keys"]],
                )

            for r in rows:
                patient = patient_at(r["device_serial"], r["t_ms"])
                if patient is None:
                    continue
                slot = None
                if (
                    chunk is not None
                    and (chunk["serial"], chunk["type"], chunk["dt"], chunk["patient"],
                         chunk["simulated"])
                    == (r["device_serial"], r["type"], r["dt_ms"], patient, r["simulated"])
                    and (r["t_ms"] - chunk["t0"]) % r["dt_ms"] == 0
                ):
                    slot = (r["t_ms"] - chunk["t0"]) // r["dt_ms"]
                    if slot >= max_points:
                        slot = None
                if slot is None:
                    flush()
                    chunk = {"serial": r["device_serial"], "type": r["type"], "dt": r["dt_ms"],
                             "patient": patient, "simulated": r["simulated"], "t0": r["t_ms"],
                             "slots": {}, "keys": []}
                    slot = 0
                chunk["slots"][slot] = r["value"]
                chunk["keys"].append(r["key"])
            flush()
        return made

    def due_traces(self, now_ms: int, limit: int = 50) -> list[Trace]:
        rows = self._conn().execute(
            "SELECT key, device_serial, type, t0_ms, dt_ms, data, patient_id, attempts, simulated"
            " FROM traces WHERE state = 'pending' AND next_try_ms <= ?"
            # Newest first: after a gap, the current heart rate reaches the
            # hospital before the backlog that fills the gap in
            " ORDER BY t0_ms DESC LIMIT ?",
            (now_ms, limit),
        ).fetchall()
        return [
            Trace(r["key"], r["device_serial"], r["type"], r["t0_ms"], r["dt_ms"],
                  tuple(json.loads(r["data"])), r["patient_id"], r["attempts"],
                  bool(r["simulated"]))
            for r in rows
        ]

    def due_readings(self, now_ms: int, limit: int = 50) -> list[Reading]:
        rows = self._conn().execute(
            "SELECT key, device_serial, type, t_ms, value, samples, patient_id, state, attempts,"
            " simulated FROM readings WHERE state = 'pending' AND next_try_ms <= ?"
            " ORDER BY t_ms DESC LIMIT ?",  # newest first, as for traces
            (now_ms, limit),
        ).fetchall()
        return [Reading(**{**dict(r), "simulated": bool(r["simulated"])}) for r in rows]

    # Delivery state, for readings or traces
    _DELIVERED = ("readings", "traces")

    def mark_sent(self, key: str, remote_id: str, now_ms: int, table: str = "readings") -> None:
        assert table in self._DELIVERED
        with self._tx() as c:
            c.execute(
                f"UPDATE {table} SET state = 'sent', remote_id = ?, sent_ms = ?,"
                " attempts = attempts + 1, last_error = NULL WHERE key = ?",
                (remote_id, now_ms, key),
            )

    def mark_retry(self, key: str, error: str, next_try_ms: int, table: str = "readings") -> None:
        assert table in self._DELIVERED
        with self._tx() as c:
            c.execute(
                f"UPDATE {table} SET attempts = attempts + 1, last_error = ?, next_try_ms = ?"
                " WHERE key = ?",
                (error, next_try_ms, key),
            )

    def mark_failed(self, key: str, error: str, table: str = "readings") -> None:
        assert table in self._DELIVERED
        with self._tx() as c:
            c.execute(
                f"UPDATE {table} SET state = 'failed', attempts = attempts + 1, last_error = ?"
                " WHERE key = ?",
                (error, key),
            )

    def requeue_sent(self, type_name: str) -> int:
        """Send already-delivered readings of one type again (e.g. after the
        hospital side changed where it stores them). The hospital's own
        duplicate check keeps a reading it still has from being stored twice."""
        with self._tx() as c:
            return c.execute(
                "UPDATE readings SET state = 'pending', next_try_ms = 0, remote_id = NULL,"
                " sent_ms = NULL WHERE state = 'sent' AND type = ?",
                (type_name,),
            ).rowcount

    def retry_failed(self) -> int:
        """Put permanently failed readings and traces back in the queue (after fixing the cause)."""
        with self._tx() as c:
            return sum(
                c.execute(
                    f"UPDATE {t} SET state = 'pending', next_try_ms = 0 WHERE state = 'failed'"
                ).rowcount
                for t in self._DELIVERED
            )

    # --- assignments ----------------------------------------------------

    @staticmethod
    def _patient_at(c: sqlite3.Connection, serial: str, t_ms: int) -> str | None:
        row = c.execute(
            "SELECT patient_id FROM assignments WHERE device_serial = ? AND start_ms <= ?"
            " AND (end_ms IS NULL OR end_ms > ?) ORDER BY start_ms DESC LIMIT 1",
            (serial, t_ms, t_ms),
        ).fetchone()
        return row["patient_id"] if row else None

    def assign(self, serial: str, patient_id: str, now_ms: int, start_ms: int | None = None) -> tuple[int, int]:
        """Assign a device to a patient. Returns (start_ms, readings released).

        Without start_ms, the assignment starts now if the device is currently
        assigned to someone else, otherwise where its last assignment ended (or
        at the beginning), so readings held while it was unassigned go to this
        patient.
        """
        with self._tx() as c:
            current = c.execute(
                "SELECT id, patient_id, start_ms FROM assignments"
                " WHERE device_serial = ? AND end_ms IS NULL",
                (serial,),
            ).fetchone()
            if start_ms is None:
                if current is not None:
                    start_ms = now_ms
                else:
                    last = c.execute(
                        "SELECT MAX(end_ms) AS e FROM assignments WHERE device_serial = ?",
                        (serial,),
                    ).fetchone()
                    start_ms = last["e"] or 0
            if current is not None:
                c.execute(
                    "UPDATE assignments SET end_ms = ? WHERE id = ?",
                    (max(start_ms, current["start_ms"]), current["id"]),
                )
            c.execute(
                "INSERT INTO assignments (device_serial, patient_id, start_ms) VALUES (?, ?, ?)",
                (serial, patient_id, start_ms),
            )
            released = c.execute(
                "UPDATE readings SET patient_id = ?, state = 'pending', next_try_ms = 0"
                " WHERE device_serial = ? AND state = 'held' AND t_ms >= ?",
                (patient_id, serial, start_ms),
            ).rowcount
            return start_ms, released

    def replace_assignments(self, rows: list[tuple[str, str, int, int | None]]) -> int:
        """Mirror the hospital's associations: (serial, patient_id, start_ms,
        end_ms or None). Held readings that now have a patient are released;
        new traces follow from make_traces(). Returns readings released."""
        with self._tx() as c:
            c.execute("DELETE FROM assignments")
            c.executemany(
                "INSERT INTO assignments (device_serial, patient_id, start_ms, end_ms) VALUES (?, ?, ?, ?)",
                rows,
            )
            released = 0
            for r in c.execute(
                "SELECT key, device_serial, t_ms FROM readings WHERE state = 'held'"
            ).fetchall():
                patient = self._patient_at(c, r["device_serial"], r["t_ms"])
                if patient is not None:
                    released += c.execute(
                        "UPDATE readings SET patient_id = ?, state = 'pending', next_try_ms = 0"
                        " WHERE key = ?",
                        (patient, r["key"]),
                    ).rowcount
            return released

    def unassign(self, serial: str, now_ms: int) -> bool:
        with self._tx() as c:
            return (
                c.execute(
                    "UPDATE assignments SET end_ms = ? WHERE device_serial = ? AND end_ms IS NULL",
                    (now_ms, serial),
                ).rowcount
                > 0
            )

    # --- encounters -----------------------------------------------------

    def encounter_for(self, patient_id: str, day: str) -> str | None:
        row = self._conn().execute(
            "SELECT encounter_id FROM encounters WHERE patient_id = ? AND day = ?",
            (patient_id, day),
        ).fetchone()
        return row["encounter_id"] if row else None

    def save_encounter(self, patient_id: str, day: str, encounter_id: str) -> None:
        with self._tx() as c:
            c.execute(
                "INSERT OR REPLACE INTO encounters VALUES (?, ?, ?)",
                (patient_id, day, encounter_id),
            )

    # --- status ---------------------------------------------------------

    def devices(self) -> list[dict]:
        c = self._conn()
        out = []
        for d in c.execute("SELECT * FROM devices ORDER BY serial").fetchall():
            serial = d["serial"]
            assigned = c.execute(
                "SELECT patient_id, start_ms FROM assignments"
                " WHERE device_serial = ? AND end_ms IS NULL",
                (serial,),
            ).fetchone()
            latest = {
                r["type"]: {"t": r["t_ms"], "v": r["value"], "simulated": bool(r["simulated"])}
                for r in c.execute(
                    "SELECT type, t_ms, value, simulated FROM samples s WHERE device_serial = ?"
                    " AND t_ms = (SELECT MAX(t_ms) FROM samples"
                    "             WHERE device_serial = s.device_serial AND type = s.type)",
                    (serial,),
                )
            }
            readings = {
                r["state"]: r["n"]
                for r in c.execute(
                    "SELECT state, COUNT(*) AS n FROM readings WHERE device_serial = ? GROUP BY state",
                    (serial,),
                )
            }
            traces = {
                r["state"]: r["n"]
                for r in c.execute(
                    "SELECT state, COUNT(*) AS n FROM traces WHERE device_serial = ? GROUP BY state",
                    (serial,),
                )
            }
            out.append(
                {
                    "serial": serial,
                    "fw": d["fw"],
                    "gateway": d["gateway_serial"],
                    "last_seen": d["last_seen_ms"],
                    "patient_id": assigned["patient_id"] if assigned else None,
                    "latest": latest,
                    "readings": readings,
                    "traces": traces,
                }
            )
        return out

    def last_errors(self, limit: int = 5) -> list[dict]:
        rows = self._conn().execute(
            "SELECT key, state, attempts, last_error, t FROM ("
            "  SELECT key, state, attempts, last_error, t_ms AS t FROM readings"
            "   WHERE last_error IS NOT NULL AND state != 'sent'"
            "  UNION ALL"
            "  SELECT key, state, attempts, last_error, t0_ms AS t FROM traces"
            "   WHERE last_error IS NOT NULL AND state != 'sent'"
            ") ORDER BY t DESC LIMIT ?",
            (limit,),
        ).fetchall()
        return [dict(r) for r in rows]

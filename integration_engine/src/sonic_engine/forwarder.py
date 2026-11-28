"""The forwarder: a background thread that turns samples into readings and
delivers them to the hospital, retrying with backoff.

Every forward_period_s (2 s):
  1. traces: new series samples of assigned devices become trace chunks
     (the live trace, unaveraged);
  2. close windows: samples whose window ended more than window_grace_s ago
     become one reading (median) each: the summary;
  3. send due traces, then due readings, oldest first. Traces go first: they
     are what makes the trace live.

A temporary error (network, login, server) pauses all sending for 30 s,
doubling up to 10 min while errors continue: the next reading would most
likely fail the same way, and a failure can have side effects on the
hospital side (e.g. an encounter created but not recorded), so nothing is
tried again before the pause ends. A permanent rejection fails only that
reading.
"""

import logging
import threading
import time

from .config import Settings
from .hospital import Hospital, PermanentError
from .store import Store

log = logging.getLogger(__name__)


def now_ms() -> int:
    return int(time.time() * 1000)


def backoff_ms(attempts: int) -> int:
    return min(30 * 2**attempts, 600) * 1000


class Forwarder:
    def __init__(self, settings: Settings, store: Store, hospital: Hospital, clock=now_ms):
        self.s = settings
        self.store = store
        self.hospital = hospital
        self.clock = clock
        self._stop = threading.Event()
        self._thread: threading.Thread | None = None
        self._errors = 0  # consecutive temporary errors
        self._paused_until = 0
        self._next_sync = 0

    def _deliver(self, table: str, items, send, now: int, counts: dict) -> bool:
        """Send items in order. False if a temporary error paused sending."""
        for item in items:
            try:
                remote_id = send(item)
            except PermanentError as e:
                log.error("%s %s rejected: %s", table[:-1], item.key, e)
                self.store.mark_failed(item.key, str(e), table)
                counts["failed"] += 1
                continue
            except Exception as e:  # temporary: network, auth, server error
                pause = backoff_ms(self._errors)
                self._errors += 1
                self._paused_until = now + pause
                log.warning("%s %s not sent; pausing %d s: %s", table[:-1], item.key, pause // 1000, e)
                self.store.mark_retry(item.key, str(e), self._paused_until, table)
                counts["retry"] += 1
                return False
            self._errors = 0
            self.store.mark_sent(item.key, remote_id, self.clock(), table)
            counts["sent" if table == "readings" else "traced"] += 1
        return True

    def sync_assignments(self, now: int) -> None:
        """Mirror the hospital's wearable-to-patient associations. If it can't
        be reached, the last copy stays in use (unknown wearables stay held)."""
        fetch = getattr(self.hospital, "assignments", None)
        if fetch is None or self.s.assignment_sync_s <= 0 or now < self._next_sync:
            return
        self._next_sync = now + int(self.s.assignment_sync_s * 1000)
        try:
            rows = fetch()
        except Exception as e:
            log.warning("could not sync wearable assignments, keeping the last copy: %s", e)
            return
        released = self.store.replace_assignments(rows)
        if released:
            log.info("wearable assignments synced: %d held readings released", released)

    def tick(self) -> dict:
        now = self.clock()
        self.sync_assignments(now)
        new_traces = self.store.make_traces(self.s.trace_max_points) if self.s.trace else 0
        closed = self.store.close_windows(
            now, self.s.reading_interval_s * 1000, self.s.window_grace_s * 1000
        )
        counts = {"closed": closed, "new_traces": new_traces, "traced": 0, "sent": 0,
                  "failed": 0, "retry": 0}
        if now < self._paused_until:
            return counts
        if self._deliver("traces", self.store.due_traces(now), self.hospital.send_trace, now, counts):
            self._deliver("readings", self.store.due_readings(now), self.hospital.send, now, counts)
        if closed or counts["sent"] or counts["failed"] or counts["retry"]:
            log.info(
                "summaries: %d new, %d sent; traces sent: %d; %d rejected, %d to retry",
                closed, counts["sent"], counts["traced"], counts["failed"], counts["retry"],
            )
        return counts

    def _run(self) -> None:
        while not self._stop.wait(self.s.forward_period_s):
            try:
                self.tick()
            except Exception:
                log.exception("forwarder round failed")

    def start(self) -> None:
        self._stop.clear()
        self._thread = threading.Thread(target=self._run, name="forwarder", daemon=True)
        self._thread.start()

    def stop(self) -> None:
        self._stop.set()
        if self._thread:
            self._thread.join(timeout=30)

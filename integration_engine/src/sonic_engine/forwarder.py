"""The forwarder: a background thread that turns samples into readings and
delivers them to the hospital, retrying with backoff.

Every forward_period_s:
  1. close windows: samples whose window ended more than window_grace_s ago
     become one reading (median) each;
  2. send due readings, oldest first.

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

    def tick(self) -> dict:
        now = self.clock()
        closed = self.store.close_windows(
            now, self.s.reading_interval_s * 1000, self.s.window_grace_s * 1000
        )
        sent = failed = retry = 0
        if now < self._paused_until:
            return {"closed": closed, "sent": 0, "failed": 0, "retry": 0}
        for reading in self.store.due_readings(now):
            try:
                remote_id = self.hospital.send(reading)
            except PermanentError as e:
                log.error("reading %s rejected: %s", reading.key, e)
                self.store.mark_failed(reading.key, str(e))
                failed += 1
                continue
            except Exception as e:  # temporary: network, auth, server error
                pause = backoff_ms(self._errors)
                self._errors += 1
                self._paused_until = now + pause
                log.warning("reading %s not sent; pausing %d s: %s", reading.key, pause // 1000, e)
                self.store.mark_retry(reading.key, str(e), self._paused_until)
                retry += 1
                break
            self._errors = 0
            self.store.mark_sent(reading.key, remote_id, self.clock())
            sent += 1
        if closed or sent or failed or retry:
            log.info("readings: %d new, %d sent, %d rejected, %d to retry", closed, sent, failed, retry)
        return {"closed": closed, "sent": sent, "failed": failed, "retry": retry}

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

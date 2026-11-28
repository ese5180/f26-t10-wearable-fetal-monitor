"""Hospital connectors: where readings go.

A connector has one job: deliver one reading and return the hospital's id
for it. Raise PermanentError when the hospital rejected the reading itself
(retrying can't help); any other exception means "try again later".
"""

from typing import Protocol

from ..config import Settings
from ..store import Reading, Store, Trace


class PermanentError(Exception):
    """The hospital rejected this reading; it is marked failed, not retried."""


class Hospital(Protocol):
    name: str

    def send(self, reading: Reading) -> str: ...

    def send_trace(self, trace: Trace) -> str: ...


def make_hospital(settings: Settings, store: Store) -> Hospital:
    if settings.hospital == "openemr":
        from .openemr import OpenEMR

        return OpenEMR(settings, store)
    if settings.hospital == "log":
        from .log import LogHospital

        return LogHospital()
    raise ValueError(f"SONIC_HOSPITAL must be 'openemr' or 'log', not {settings.hospital!r}")

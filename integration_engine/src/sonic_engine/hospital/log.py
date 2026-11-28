"""Connector that sends nowhere: logs the FHIR Observation it would send.

For running the engine without a hospital, and for seeing the mapping.
"""

import json
import logging

from .. import fhir
from ..store import Reading, Trace

log = logging.getLogger(__name__)


class LogHospital:
    name = "log"

    def send(self, reading: Reading) -> str:
        assert reading.patient_id is not None
        obs = fhir.observation(reading, reading.patient_id)
        log.info("would send %s", json.dumps(obs))
        return "logged"

    def send_trace(self, trace: Trace) -> str:
        obs = fhir.trace_observation(trace, trace.patient_id)
        log.info("would send trace %s", json.dumps(obs))
        return "logged"

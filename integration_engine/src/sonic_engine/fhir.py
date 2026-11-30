"""FHIR R4 resources the engine sends. Plain dicts, no FHIR library.

Mapping rules are in contract/README.md ("FHIR mapping").
"""

from datetime import datetime

from .registry import TYPES
from .store import Reading, Trace

LOINC = "http://loinc.org"
UCUM = "http://unitsofmeasure.org"
OBSERVATION_CATEGORY = "http://terminology.hl7.org/CodeSystem/observation-category"
ACT_CODE = "http://terminology.hl7.org/CodeSystem/v3-ActCode"
OBSERVATION_ID_SYSTEM = "urn:sonic-squad:observation"
DEVICE_ID_SYSTEM = "urn:sonic-squad:device-serial"
# "Test health data": the security label FHIR uses for data that isn't about a
# real measurement of the patient
ACT_REASON = "http://terminology.hl7.org/CodeSystem/v3-ActReason"
SIMULATED_NOTE = "Simulated by the wearable's built-in simulator, not a measurement"


def _mark_simulated(obs: dict, simulated: bool) -> dict:
    """Simulated readings: labelled test data (meta.security HTEST) with a note."""
    if simulated:
        obs["meta"] = {"security": [{"system": ACT_REASON, "code": "HTEST", "display": "test health data"}]}
        obs["note"] = [{"text": SIMULATED_NOTE}]
    return obs


def fhir_datetime(t_ms: int) -> str:
    """FHIR dateTime in the engine host's local time zone, with its offset.

    Local rather than UTC so the times in the EHR's screens read naturally
    even if it drops the offset when storing.
    """
    return datetime.fromtimestamp(t_ms / 1000).astimezone().isoformat(timespec="seconds")


def local_day(t_ms: int) -> str:
    return datetime.fromtimestamp(t_ms / 1000).astimezone().date().isoformat()


def local_day_start_ms(t_ms: int) -> int:
    """Local midnight at the start of t_ms's day."""
    day = datetime.fromtimestamp(t_ms / 1000).replace(hour=0, minute=0, second=0, microsecond=0)
    return int(day.astimezone().timestamp() * 1000)


def _round(value: float, unit: str) -> float | int:
    return round(value) if unit in ("/min", "%") else round(value, 1)


def observation(reading: Reading, patient_id: str, encounter_id: str | None = None) -> dict:
    t = TYPES[reading.type]
    obs = {
        "resourceType": "Observation",
        "identifier": [{"system": OBSERVATION_ID_SYSTEM, "value": reading.key}],
        "status": "final",
        "category": [
            {
                "coding": [
                    {"system": OBSERVATION_CATEGORY, "code": "vital-signs", "display": "Vital Signs"}
                ]
            }
        ],
        "code": {
            "coding": [{"system": LOINC, "code": t.loinc, "display": t.display}],
            "text": t.display,
        },
        "subject": {"reference": f"Patient/{patient_id}"},
        "effectiveDateTime": fhir_datetime(reading.t_ms),
        "valueQuantity": {
            "value": _round(reading.value, t.unit),
            "unit": t.unit,
            "system": UCUM,
            "code": t.unit,
        },
        "device": {
            "identifier": {"system": DEVICE_ID_SYSTEM, "value": reading.device_serial},
            "display": f"Sonic Squad wearable {reading.device_serial}",
        },
    }
    if encounter_id:
        obs["encounter"] = {"reference": f"Encounter/{encounter_id}"}
    return _mark_simulated(obs, reading.simulated)


def trace_observation(trace: Trace, patient_id: str, encounter_id: str | None = None) -> dict:
    """The live trace: consecutive values as FHIR SampledData (value = origin +
    data, one every period ms from effectiveDateTime; "E" = no value)."""
    t = TYPES[trace.type]
    obs = {
        "resourceType": "Observation",
        "identifier": [{"system": OBSERVATION_ID_SYSTEM, "value": trace.key}],
        "status": "final",
        "category": [
            {
                "coding": [
                    {"system": OBSERVATION_CATEGORY, "code": "vital-signs", "display": "Vital Signs"}
                ]
            }
        ],
        "code": {
            "coding": [{"system": LOINC, "code": t.loinc, "display": t.display}],
            "text": t.display,
        },
        "subject": {"reference": f"Patient/{patient_id}"},
        "effectiveDateTime": fhir_datetime(trace.t0_ms),
        "valueSampledData": {
            "origin": {"value": 0, "unit": t.unit, "system": UCUM, "code": t.unit},
            "period": trace.dt_ms,
            "dimensions": 1,
            "data": " ".join("E" if v is None else str(_round(v, t.unit)) for v in trace.values),
        },
        "device": {
            "identifier": {"system": DEVICE_ID_SYSTEM, "value": trace.device_serial},
            "display": f"Sonic Squad wearable {trace.device_serial}",
        },
    }
    if encounter_id:
        obs["encounter"] = {"reference": f"Encounter/{encounter_id}"}
    return _mark_simulated(obs, trace.simulated)


def monitoring_encounter(patient_id: str, start_ms: int, class_code: str) -> dict:
    return {
        "resourceType": "Encounter",
        "status": "in-progress",
        "class": {"system": ACT_CODE, "code": class_code},
        "subject": {"reference": f"Patient/{patient_id}"},
        "period": {"start": fhir_datetime(start_ms)},
        "reasonCode": [{"text": "Continuous fetal monitoring (Sonic Squad wearable)"}],
    }

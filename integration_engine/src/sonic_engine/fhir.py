"""FHIR R4 resources the engine sends. Plain dicts, no FHIR library.

Mapping rules are in contract/README.md ("FHIR mapping").
"""

from datetime import datetime

from .registry import TYPES
from .store import Reading

LOINC = "http://loinc.org"
UCUM = "http://unitsofmeasure.org"
OBSERVATION_CATEGORY = "http://terminology.hl7.org/CodeSystem/observation-category"
ACT_CODE = "http://terminology.hl7.org/CodeSystem/v3-ActCode"
OBSERVATION_ID_SYSTEM = "urn:sonic-squad:observation"
DEVICE_ID_SYSTEM = "urn:sonic-squad:device-serial"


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
    return obs


def monitoring_encounter(patient_id: str, start_ms: int, class_code: str) -> dict:
    return {
        "resourceType": "Encounter",
        "status": "in-progress",
        "class": {"system": ACT_CODE, "code": class_code},
        "subject": {"reference": f"Patient/{patient_id}"},
        "period": {"start": fhir_datetime(start_ms)},
        "reasonCode": [{"text": "Continuous fetal monitoring (Sonic Squad wearable)"}],
    }

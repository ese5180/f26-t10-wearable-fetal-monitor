"""Measurement types: the contract's type registry (contract/README.md) in code.

To add a type: add a row to the registry in contract/README.md, then here.
"""

from dataclasses import dataclass
from typing import Literal


@dataclass(frozen=True)
class MeasurementType:
    name: str
    unit: str  # UCUM, as sent in the contract
    low: float  # values outside [low, high] are dropped
    high: float
    # "patient": a patient observation, sent to the hospital.
    # "device": about the wearable, kept by the engine only.
    destination: Literal["patient", "device"]
    loinc: str | None
    display: str
    # Readings must carry a valid wearable signature (signing.py) when the
    # engine requires signatures (Settings.require_signatures)
    signed: bool = False
    # 0 means the sensor found nothing (e.g. no fetal heart rate detected):
    # kept and shown in the live trace, left out of the summary readings
    zero_not_summarized: bool = False


TYPES: dict[str, MeasurementType] = {
    t.name: t
    for t in (
        # From the XIAO's fetal heart rate service, signed by the XIAO. Any
        # value the XIAO can send (whole bpm 0-255) is kept: a real reading is
        # never dropped for being unusually low or high
        MeasurementType("fetal_heart_rate", "/min", 0, 255, "patient", "55283-6", "Fetal Heart rate",
                        signed=True, zero_not_summarized=True),
        MeasurementType("heart_rate", "/min", 20, 300, "patient", "8867-4", "Heart rate"),
        MeasurementType("body_temperature", "Cel", 30, 45, "patient", "8310-5", "Body temperature"),
        MeasurementType("ambient_temperature", "Cel", -20, 60, "device", None, "Ambient temperature"),
        MeasurementType("battery_level", "%", 0, 100, "device", None, "Battery level"),
    )
}


def forwarded(type_name: str) -> bool:
    t = TYPES.get(type_name)
    return t is not None and t.destination == "patient"

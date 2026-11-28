"""Gateway batches in: validate against the contract, flatten, store.

The JSON Schema in contract/ is the single source of truth for the batch
format; this module only adds what a schema can't say (the type registry's
valid ranges).
"""

import json
import logging
from collections.abc import Iterator
from pathlib import Path

from jsonschema import Draft202012Validator
from jsonschema.exceptions import best_match

from .registry import TYPES, forwarded
from .signing import WearableVerifier
from .store import Sample, Store

log = logging.getLogger(__name__)


class InvalidBatch(ValueError):
    """The batch breaks the contract; the gateway should drop it, not resend."""


def _closest(error):
    """For an observation matching neither shape, the error from the shape it
    was meant to be: single value if it has "t", otherwise a series."""
    if error.validator != "oneOf" or not isinstance(error.instance, dict):
        return error
    branch = 0 if "t" in error.instance else 1  # order of "oneOf" in the schema
    errors = [e for e in error.context if e.relative_schema_path[0] == branch]
    return best_match(errors) if errors else error


def _values(obs: dict) -> Iterator[tuple[int, float | None]]:
    if "t" in obs:
        yield obs["t"], obs["v"]
    else:
        for i, v in enumerate(obs["v"]):
            yield obs["t0"] + i * obs["dt_ms"], v


class Ingestor:
    def __init__(
        self,
        store: Store,
        schema_path: Path,
        verifier: WearableVerifier | None = None,
        require_signatures: bool = False,
    ):
        schema = json.loads(Path(schema_path).read_text())
        Draft202012Validator.check_schema(schema)
        self._validator = Draft202012Validator(schema)
        self._store = store
        self._verifier = verifier
        self._require = require_signatures

    def _trusted(self, serial: str, obs: dict, mtype) -> bool:
        """A signed observation must verify; an unsigned one is only taken if
        its type doesn't need a signature (or signatures aren't required)."""
        if "sig" in obs and self._verifier is not None:
            return self._verifier.verify(serial, obs)
        return not (self._require and mtype is not None and mtype.signed)

    def ingest(self, batch: object, now_ms: int) -> dict:
        errors = sorted(self._validator.iter_errors(batch), key=lambda e: list(e.absolute_path))
        if errors:
            # An observation is "one of" two shapes; name the field that's wrong
            # in the closest shape instead of "not valid under any of the schemas".
            errors = [_closest(e) for e in errors[:5]]
            raise InvalidBatch(
                "; ".join(
                    f"{'/'.join(map(str, e.absolute_path)) or '(root)'}: {e.message}" for e in errors
                )
            )
        assert isinstance(batch, dict)

        samples: list[Sample] = []
        unknown: set[str] = set()
        dropped = observations = unverified = 0
        for dev in batch["devices"]:
            for obs in dev["observations"]:
                observations += 1
                mtype = TYPES.get(obs["type"])
                if mtype is None:
                    unknown.add(obs["type"])
                if not self._trusted(dev["serial"], obs, mtype):
                    # Unsigned, or not signed by this XIAO: the gateway (or
                    # someone between it and the XIAO) can't be taken on trust
                    n = len(obs["v"]) if isinstance(obs["v"], list) else 1
                    unverified += n
                    log.warning("%s %s: %d readings without a valid wearable signature, dropped",
                                dev["serial"], obs["type"], n)
                    continue
                for t_ms, v in _values(obs):
                    # null, or out of the type's valid range: no value for that slot
                    if v is None or (mtype is not None and not mtype.low <= v <= mtype.high):
                        dropped += 1
                        continue
                    samples.append(
                        Sample(dev["serial"], obs["type"], t_ms, float(v),
                               forwarded(obs["type"]), obs.get("dt_ms"))
                    )

        result = self._store.ingest(
            batch["batch_id"],
            batch["gateway"]["serial"],
            [(d["serial"], d.get("fw")) for d in batch["devices"]],
            samples,
            observations,
            now_ms,
        )
        return {
            "batch_id": batch["batch_id"],
            "new_batch": result.new_batch,
            "accepted": result.accepted,
            "duplicates": result.duplicates,
            "dropped": dropped,
            "unverified": unverified,
            "unknown_types": sorted(unknown),
        }

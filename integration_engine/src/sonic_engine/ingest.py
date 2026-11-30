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
from .signing import Check, InvalidCertificate, WearableVerifier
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
        hold_ms: int = 3_600_000,
    ):
        schema = json.loads(Path(schema_path).read_text())
        Draft202012Validator.check_schema(schema)
        self._validator = Draft202012Validator(schema)
        self._store = store
        self._verifier = verifier
        self._require = require_signatures
        self._hold_ms = hold_ms

    def _check(self, serial: str, obs: dict, mtype) -> Check:
        """A signed observation must verify; an unsigned one is only taken if
        its type doesn't need a signature (or signatures aren't required)."""
        if "sig" in obs and self._verifier is not None:
            return self._verifier.check(serial, obs)
        return Check.BAD if self._require and mtype is not None and mtype.signed else Check.OK

    @staticmethod
    def _samples(serial: str, obs: dict, mtype) -> tuple[list[Sample], int]:
        """An observation's values as samples, and how many were dropped."""
        samples, dropped = [], 0
        for t_ms, v in _values(obs):
            # null, or out of the type's valid range: no value for that slot
            if v is None or (mtype is not None and not mtype.low <= v <= mtype.high):
                dropped += 1
                continue
            samples.append(
                Sample(serial, obs["type"], t_ms, float(v), forwarded(obs["type"]), obs.get("dt_ms"),
                       obs.get("simulated") is True)
            )
        return samples, dropped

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
        held: list[tuple[str, dict]] = []
        unknown: set[str] = set()
        dropped = observations = unverified = 0
        for dev in batch["devices"]:
            for obs in dev["observations"]:
                observations += 1
                mtype = TYPES.get(obs["type"])
                if mtype is None:
                    unknown.add(obs["type"])
                check = self._check(dev["serial"], obs, mtype)
                n = len(obs["v"]) if isinstance(obs["v"], list) else 1
                if check is Check.NO_CERT:
                    # Signed, but the XIAO's certificate hasn't arrived yet
                    # (the gateway forwards it after the handshake): keep it
                    held.append((dev["serial"], obs))
                    continue
                if check is Check.BAD:
                    # Unsigned, or not signed by this XIAO: the gateway (or
                    # someone between it and the XIAO) can't be taken on trust
                    unverified += n
                    log.warning("%s %s: %d readings without a valid wearable signature, dropped",
                                dev["serial"], obs["type"], n)
                    continue
                new, d = self._samples(dev["serial"], obs, mtype)
                samples += new
                dropped += d

        if held:
            log.info("%d observations held until the wearable's certificate arrives", len(held))
        self._store.expire_held(now_ms - self._hold_ms)
        result = self._store.ingest(
            batch["batch_id"],
            batch["gateway"]["serial"],
            [(d["serial"], d.get("fw")) for d in batch["devices"]],
            samples,
            observations,
            now_ms,
            held,
        )
        return {
            "batch_id": batch["batch_id"],
            "new_batch": result.new_batch,
            "accepted": result.accepted,
            "duplicates": result.duplicates,
            "dropped": dropped,
            "unverified": unverified,
            "held": len(held) if result.new_batch else 0,
            "unknown_types": sorted(unknown),
        }

    def register_wearable(self, serial: str, der: bytes, gateway: str, now_ms: int) -> dict:
        """A gateway forwarded a XIAO's certificate: check it, keep it, and
        store the readings that were waiting for it. InvalidCertificate if
        it isn't a wearable certificate for serial."""
        if self._verifier is None:
            raise InvalidCertificate("this engine doesn't check wearable signatures")
        self._verifier.accept(serial, der)
        new = self._store.put_wearable_cert(serial, der, gateway, now_ms)
        if new:
            log.info("wearable %s: certificate registered (via gateway %s)", serial, gateway)

        self._store.expire_held(now_ms - self._hold_ms)
        samples: list[Sample] = []
        released = bad = 0
        for obs in self._store.take_held(serial):
            mtype = TYPES.get(obs["type"])
            if self._verifier.check(serial, obs) is not Check.OK:
                bad += len(obs["v"]) if isinstance(obs["v"], list) else 1
                continue
            new_samples, _ = self._samples(serial, obs, mtype)
            samples += new_samples
            released += 1
        accepted = 0
        if released:
            accepted = self._store.ingest(
                f"held:{serial}:{now_ms}", gateway, [(serial, None)], samples, released, now_ms
            ).accepted
            log.info("wearable %s: %d held observations verified and stored", serial, released)
        if bad:
            log.warning("wearable %s: %d held readings had invalid signatures, dropped", serial, bad)
        return {"serial": serial, "new": new, "released": accepted, "unverified": bad}

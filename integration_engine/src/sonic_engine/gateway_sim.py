"""gateway-sim: pretend to be the gateway and its XIAOs.

Sends contract batches (contract/README.md) to the engine the way the
gateway does: every --period seconds (10), one batch with each XIAO's fetal
heart rate series (one value per --dt seconds, 1) and an ambient temperature, with
retries and backoff, keeping batch_ids unchanged when resending. Like the
gateway, it connects over HTTPS, checks the engine's certificate against the
server CA, and presents its own client certificate (pki/make-certs.sh
gateway <serial>); --gateway-serial must match that certificate's CN.

  uv run gateway-sim                      2 XIAOs, live, every 10 s
  uv run gateway-sim --backfill 30 --count 30 --period 60
                                          30 minutes of history, sent at once
  uv run gateway-sim --duplicate --count 1    send each batch twice
  uv run gateway-sim --invalid            one bad batch, expect 422

Fetal heart rate is sent like a real XIAO's: 5-reading batches, numbered
(seq) and signed with that XIAO's wearable key, which the engine requires
(SONIC_REQUIRE_SIGNATURES). Make a key for each simulated XIAO first:
  pki/make-certs.sh wearable 5100000000000001   (and ...0002, ...)
Without one, its readings go unsigned and the engine drops them.
"""

import argparse
import base64
import math
import random
import sys
import time
from collections import deque
from dataclasses import dataclass, field
from pathlib import Path

import httpx

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec

from .config import PKI
from .signing import BATCH_MAX, LABEL, signed_body
from .tls import client_context

DROP = {400, 413, 422}  # the engine will never accept these: drop, don't resend


@dataclass
class SimXiao:
    """A XIAO with a made-up but plausible fetal heart rate."""

    serial: str
    baseline: float
    rng: random.Random
    accel_until: float = 0.0
    phase: float = field(default_factory=lambda: random.uniform(0, 2 * math.pi))
    simulated: bool = False  # flag the batches as a XIAO in "fhr source sim" does

    def fhr(self, t: float) -> int:
        if self.rng.random() < 0.02:
            return 0  # no heart rate detected for this slot (as the XIAO sends it)
        if t >= self.accel_until and self.rng.random() < 0.01:
            self.accel_until = t + self.rng.uniform(15, 40)  # acceleration
        accel = 18 if t < self.accel_until else 0
        drift = 4 * math.sin(t / 600 + self.phase)  # slow wander over ~1 h
        return round(self.baseline + drift + accel + self.rng.gauss(0, 3))

    def key(self):
        """This XIAO's wearable key (pki/make-certs.sh wearable <serial>), or None."""
        if not hasattr(self, "_key"):
            path = PKI / "wearables" / f"{self.serial}.key"
            self._key = (serialization.load_pem_private_key(path.read_bytes(), None)
                         if path.exists() else None)
            if self._key is None:
                print(f"warning: {path} missing, {self.serial} sends unsigned readings "
                      f"(run pki/make-certs.sh wearable {self.serial})")
        return self._key

    def fhr_batches(self, start: float, n: int, dt: float) -> list[dict]:
        """n readings from start as the XIAO sends them: batches of 5, signed."""
        dt_ms = int(dt * 1000)
        out = []
        for i in range(0, n, BATCH_MAX):
            t0 = int(start * 1000) + i * dt_ms
            values = [self.fhr(start + (i + j) * dt) for j in range(min(BATCH_MAX, n - i))]
            obs = {"type": "fetal_heart_rate", "seq": (t0 // dt_ms) % 2**32, "t0": t0,
                   "dt_ms": dt_ms, "v": [max(0, min(255, v)) for v in values],
                   "simulated": self.simulated}
            if self.key() is not None:
                der = self.key().sign(LABEL + signed_body(obs), ec.ECDSA(hashes.SHA256()))
                obs["sig"] = base64.b64encode(der).decode()
            out.append(obs)
        return out

    def ambient_c(self, t: float) -> float:
        return round(22 + 1.5 * math.sin(t / 1800 + self.phase) + self.rng.gauss(0, 0.1), 1)


class Sim:
    def __init__(self, args):
        self.a = args
        rng = random.Random(args.seed)
        self.gateway = args.gateway_serial
        self.boot = args.boot if args.boot is not None else rng.randrange(1, 10_000)
        self.seq = 0
        self.xiaos = [
            # 16 hex characters like a real XIAO's serial, so they can be
            # linked on OpenEMR's Fetal Heart Rate card: 5100000000000001, ...
            SimXiao(f"51{n:014X}", rng.uniform(130, 150), random.Random(rng.random()),
                    simulated=args.simulated)
            for n in range(1, args.devices + 1)
        ]
        cert = args.cert or PKI / "gateways" / f"{self.gateway}.crt"
        key = args.key or cert.with_suffix(".key")
        for path in (cert, key, args.ca):
            if not path.exists():
                sys.exit(f"error: {path} missing; run pki/make-certs.sh gateway {self.gateway}")
        self.http = httpx.Client(timeout=15, verify=client_context(str(args.ca), str(cert), str(key)))
        self.queue: deque[dict] = deque()

    def batch(self, start: float) -> dict:
        """One period of data, starting at `start` (seconds since epoch)."""
        n = int(self.a.period // self.a.dt)
        self.seq += 1
        devices = []
        for x in self.xiaos:
            obs = x.fhr_batches(start, n, self.a.dt)
            if not self.a.no_temp:
                obs.append({"type": "ambient_temperature", "t": int(start * 1000), "v": x.ambient_c(start)})
            devices.append({"serial": x.serial, "fw": "0.0.0-sim", "observations": obs})
        return {
            "schema": 1,
            "batch_id": f"{self.gateway}-{self.boot}-{self.seq}",
            "gateway": {"serial": self.gateway, "fw": "0.0.0-sim"},
            "sent_at": int(time.time() * 1000),
            "devices": devices,
        }

    def post(self, batch: dict) -> int | None:
        try:
            r = self.http.post(self.a.url, json=batch)
        except httpx.HTTPError as e:
            print(f"  {batch['batch_id']}: no response ({e.__class__.__name__}: {e})")
            return None
        print(f"  {batch['batch_id']}: {r.status_code} {r.text}")
        return r.status_code

    def flush(self) -> bool:
        """Send queued batches in order, like the gateway. False if one must wait."""
        while self.queue:
            batch = self.queue[0]
            status = self.post(batch)
            if status is not None and (200 <= status < 300 or status in DROP):
                if status in DROP:
                    print(f"  dropping {batch['batch_id']} (the engine will never accept it)")
                self.queue.popleft()
                if self.a.duplicate and status < 300:
                    print("  resending it (--duplicate):")
                    self.post(batch)
                continue
            return False
        return True

    def run(self) -> None:
        a = self.a
        print(
            f"gateway {self.gateway} boot {self.boot}: {len(self.xiaos)} XIAOs "
            f"({', '.join(x.serial for x in self.xiaos)}) -> {a.url}"
        )
        if a.invalid:
            bad = self.batch(time.time() - a.period)
            bad["devices"][0]["observations"][0]["t0"] //= 1000  # seconds instead of ms
            print("sending an invalid batch (seconds instead of milliseconds):")
            self.post(bad)
            return

        start = time.time() - a.backfill * 60 if a.backfill else time.time()
        start -= start % a.dt
        sent = 0
        retry_delay = 2.0
        while a.count is None or sent < a.count:
            end = start + a.period
            wait = end - time.time()
            if wait > 0:  # live: wait for the period to finish, like the gateway
                time.sleep(wait)
            self.queue.append(self.batch(start))
            sent += 1
            start = end
            print(f"batch {sent}{'' if a.count is None else f'/{a.count}'} ({len(self.queue)} queued):")
            while not self.flush():  # engine down: keep everything, retry (Ctrl-C to give up)
                print(f"  retrying in {retry_delay:.0f} s")
                time.sleep(retry_delay)
                retry_delay = min(retry_delay * 2, a.period)
            retry_delay = 2.0


def main(argv: list[str] | None = None) -> None:
    p = argparse.ArgumentParser(
        prog="gateway-sim", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    p.add_argument("--url", default="https://localhost:8443/v1/ingest")
    p.add_argument("--ca", type=Path, default=PKI / "server-ca.crt", help="CA the engine's certificate must chain to")
    p.add_argument("--cert", type=Path, help="client certificate (default pki/out/gateways/<serial>.crt)")
    p.add_argument("--key", type=Path, help="client key (default next to the certificate)")
    p.add_argument("--devices", type=int, default=2, help="number of XIAOs")
    p.add_argument("--period", type=float, default=10, help="seconds per batch")
    p.add_argument("--dt", type=float, default=1, help="seconds between heart rate values")
    p.add_argument("--count", type=int, help="stop after this many batches")
    p.add_argument("--backfill", type=float, default=0, help="start this many minutes in the past")
    p.add_argument("--gateway-serial", default="SIMGW0001")
    p.add_argument("--boot", type=int, help="boot count in batch ids (default random)")
    p.add_argument("--seed", type=int, default=1, help="same seed, same XIAOs and heart rates")
    p.add_argument("--no-temp", action="store_true", help="heart rate only")
    p.add_argument("--simulated", action="store_true",
                   help="flag the heart rate as simulated (as a XIAO with \"fhr source sim\")")
    p.add_argument("--duplicate", action="store_true", help="send every batch twice")
    p.add_argument("--invalid", action="store_true", help="send one invalid batch and exit")
    args = p.parse_args(argv)
    if args.dt <= 0 or args.period < args.dt:
        sys.exit("error: need 0 < --dt <= --period")
    try:
        Sim(args).run()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()

"""Wearable signatures (SEC 04): the engine checks each XIAO batch itself,
so a gateway can't change or invent readings.

The XIAO signs every 5 s batch with its wearable key (common/fhr_wire/fhr_wire.h).
The engine finds that XIAO's certificate in the wearable certificates
directory (pki/make-certs.sh wearable <serial> writes it there), checks it
was issued by the wearable CA and names that serial, then checks the
signature over the batch rebuilt from the JSON (contract/README.md,
"Signed readings"). Validity dates are not checked, as on the devices.
"""

import base64
import binascii
import logging
import struct
from pathlib import Path

from cryptography import x509
from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.x509.oid import NameOID

log = logging.getLogger(__name__)

LABEL = b"SonicFHR1"
WIRE_VERSION = 1
BATCH_MAX = 5


def signed_body(obs: dict) -> bytes | None:
    """The bytes the XIAO signed (after LABEL), or None if obs can't be one of its batches."""
    seq, t0, dt, values = obs.get("seq"), obs.get("t0"), obs.get("dt_ms"), obs.get("v")
    if not (isinstance(seq, int) and 0 <= seq < 2**32 and isinstance(t0, int)
            and isinstance(dt, int) and 0 < dt < 2**16
            and isinstance(values, list) and 1 <= len(values) <= BATCH_MAX):
        return None
    raw = []
    for v in values:
        if v is None:
            raw.append(0)  # "no reading" is 0 on the wire
        elif isinstance(v, int) and not isinstance(v, bool) and 1 <= v <= 255:
            raw.append(v)
        else:
            return None  # the XIAO only sends whole bpm 1-255
    return struct.pack("<BIqHB", WIRE_VERSION, seq, t0, dt, len(raw)) + bytes(raw)


class WearableVerifier:
    def __init__(self, ca_path: Path, certs_dir: Path):
        self._ca_path = Path(ca_path)
        self._certs_dir = Path(certs_dir)
        self._ca: x509.Certificate | None = None
        self._keys: dict[str, ec.EllipticCurvePublicKey] = {}
        self._warned: set[str] = set()

    def _warn_once(self, key: str, msg: str, *args) -> None:
        if key not in self._warned:
            self._warned.add(key)
            log.warning(msg, *args)

    def _ca_cert(self) -> x509.Certificate | None:
        if self._ca is None:
            try:
                self._ca = x509.load_pem_x509_certificate(self._ca_path.read_bytes())
            except (OSError, ValueError) as e:
                self._warn_once("ca", "wearable CA %s unusable (%s): no readings can be verified",
                                self._ca_path, e)
        return self._ca

    def public_key(self, serial: str) -> ec.EllipticCurvePublicKey | None:
        """The verified public key of this XIAO, or None (logged once)."""
        if serial in self._keys:
            return self._keys[serial]
        ca = self._ca_cert()
        if ca is None:
            return None
        path = self._certs_dir / f"{serial}.crt"
        try:
            cert = x509.load_pem_x509_certificate(path.read_bytes())
            cert.verify_directly_issued_by(ca)
        except FileNotFoundError:
            # Not cached: a certificate added later is picked up without a restart
            self._warn_once(f"missing/{serial}", "no certificate for wearable %s (%s): "
                            "its readings are dropped", serial, path)
            return None
        except (OSError, ValueError, TypeError, InvalidSignature) as e:
            self._warn_once(f"bad/{serial}", "certificate %s not from the wearable CA (%s)", path, e)
            return None
        cns = cert.subject.get_attributes_for_oid(NameOID.COMMON_NAME)
        key = cert.public_key()
        if not cns or cns[0].value != serial or not isinstance(key, ec.EllipticCurvePublicKey):
            self._warn_once(f"cn/{serial}", "certificate %s doesn't name wearable %s", path, serial)
            return None
        self._keys[serial] = key
        return key

    def verify(self, serial: str, obs: dict) -> bool:
        """obs carries a valid signature by this XIAO's wearable key."""
        body = signed_body(obs)
        sig = obs.get("sig")
        if body is None or not isinstance(sig, str):
            return False
        try:
            der = base64.b64decode(sig, validate=True)
        except (binascii.Error, ValueError):
            return False
        key = self.public_key(serial)
        if key is None:
            return False
        try:
            key.verify(der, LABEL + body, ec.ECDSA(hashes.SHA256()))
        except InvalidSignature:
            return False
        return True

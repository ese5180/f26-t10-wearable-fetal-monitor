"""Wearable signatures (SEC 04): the engine checks each XIAO batch itself,
so a gateway can't change or invent readings.

The XIAO signs every 5 s batch with its wearable key (common/fhr_wire/fhr_wire.h).
To check a signature the engine needs that XIAO's certificate: the gateway
forwards it after each handshake (POST /v1/wearables), and the engine keeps
it in its database. A certificate is only accepted if it was issued by the
wearable CA and names that serial. A certificates directory (pki/out/wearables
by default) is also read, to pre-load certificates. The signature is checked
over the batch rebuilt from the JSON (contract/README.md, "Signed readings").
Validity dates are not checked, as on the devices.
"""

import base64
import binascii
import logging
import struct
from collections.abc import Callable
from enum import Enum
from pathlib import Path

from cryptography import x509
from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.x509.oid import NameOID

log = logging.getLogger(__name__)

LABEL = b"SonicFHR1"
WIRE_VERSION = 2
FLAG_SIMULATED = 0x01
BATCH_MAX = 5


def signed_body(obs: dict) -> bytes | None:
    """The bytes the XIAO signed (after LABEL), or None if obs can't be one of its batches."""
    seq, t0, dt, values = obs.get("seq"), obs.get("t0"), obs.get("dt_ms"), obs.get("v")
    simulated = obs.get("simulated")
    if not (isinstance(seq, int) and 0 <= seq < 2**32 and isinstance(t0, int)
            and isinstance(dt, int) and 0 < dt < 2**16 and isinstance(simulated, bool)
            and isinstance(values, list) and 1 <= len(values) <= BATCH_MAX):
        return None
    # The XIAO only sends whole bpm 0-255 (0 = no heart rate detected)
    if not all(isinstance(v, int) and not isinstance(v, bool) and 0 <= v <= 255 for v in values):
        return None
    flags = FLAG_SIMULATED if simulated else 0
    return struct.pack("<BIqHBB", WIRE_VERSION, seq, t0, dt, len(values), flags) + bytes(values)


class Check(Enum):
    OK = "ok"
    BAD = "bad"            # not signed by this XIAO, or not a XIAO batch
    NO_CERT = "no_cert"    # this XIAO's certificate isn't known (yet)


class InvalidCertificate(ValueError):
    """Not a wearable certificate for this serial from the wearable CA."""


class WearableVerifier:
    def __init__(
        self,
        ca_path: Path,
        certs_dir: Path,
        lookup: Callable[[str], bytes | None] = lambda serial: None,
    ):
        """lookup: a stored certificate (DER) for a serial, e.g. Store.wearable_cert."""
        self._ca_path = Path(ca_path)
        self._certs_dir = Path(certs_dir)
        self._lookup = lookup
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

    def checked_key(self, serial: str, cert: x509.Certificate) -> ec.EllipticCurvePublicKey:
        """The certificate's key, if it is a wearable certificate for serial
        from the wearable CA; else InvalidCertificate."""
        ca = self._ca_cert()
        if ca is None:
            raise InvalidCertificate("the engine has no usable wearable CA")
        try:
            cert.verify_directly_issued_by(ca)
        except (ValueError, TypeError, InvalidSignature) as e:
            raise InvalidCertificate(f"not issued by the wearable CA ({e})") from e
        cns = cert.subject.get_attributes_for_oid(NameOID.COMMON_NAME)
        key = cert.public_key()
        if not cns or cns[0].value != serial:
            raise InvalidCertificate(f"certificate is for {cns[0].value if cns else '?'}, not {serial}")
        if not isinstance(key, ec.EllipticCurvePublicKey):
            raise InvalidCertificate("not an EC key")
        return key

    def accept(self, serial: str, der: bytes) -> None:
        """Check a certificate a gateway forwarded (raises InvalidCertificate),
        and use it from now on."""
        try:
            cert = x509.load_der_x509_certificate(der)
        except ValueError as e:
            raise InvalidCertificate(f"not a DER certificate ({e})") from e
        self._keys[serial] = self.checked_key(serial, cert)

    def public_key(self, serial: str) -> ec.EllipticCurvePublicKey | None:
        """This XIAO's checked public key: remembered, from the database, or
        from the certificates directory. None if there is none (yet)."""
        if serial in self._keys:
            return self._keys[serial]
        sources: list[tuple[str, Callable[[], x509.Certificate]]] = []
        der = self._lookup(serial)
        if der is not None:
            sources.append(("database", lambda: x509.load_der_x509_certificate(der)))
        path = self._certs_dir / f"{serial}.crt"
        if path.exists():
            sources.append((str(path), lambda: x509.load_pem_x509_certificate(path.read_bytes())))
        for where, load in sources:
            try:
                self._keys[serial] = self.checked_key(serial, load())
                return self._keys[serial]
            except (OSError, ValueError, InvalidCertificate) as e:
                self._warn_once(f"bad/{where}/{serial}", "wearable %s certificate from %s unusable: %s",
                                serial, where, e)
        # Not cached: a certificate that arrives later is used without a restart
        return None

    def check(self, serial: str, obs: dict) -> Check:
        """Whether obs carries a valid signature by this XIAO's wearable key."""
        body = signed_body(obs)
        sig = obs.get("sig")
        if body is None or not isinstance(sig, str):
            return Check.BAD
        try:
            der = base64.b64decode(sig, validate=True)
        except (binascii.Error, ValueError):
            return Check.BAD
        key = self.public_key(serial)
        if key is None:
            return Check.NO_CERT
        try:
            key.verify(der, LABEL + body, ec.ECDSA(hashes.SHA256()))
        except InvalidSignature:
            return Check.BAD
        return Check.OK

    def verify(self, serial: str, obs: dict) -> bool:
        return self.check(serial, obs) is Check.OK

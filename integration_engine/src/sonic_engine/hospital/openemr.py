"""OpenEMR connector: FHIR R4 Observation writes, as OpenEMR 8.5 accepts them.

Where readings land: OpenEMR's own FHIR API can only write Observations
into its vitals form, which has no fetal heart rate field. Our OpenEMR module
(emr-demo/oe-module-sonic) takes over POST /fhir/Observation for fetal heart
rate (LOINC 55283-6) and stores it in OpenEMR's Observation encounter form,
labelled "Fetal Heart rate"; other codes still go to OpenEMR's vitals path.
Without the module, OpenEMR rejects fetal heart rate (400) and the readings
are marked failed: never stored as the patient's pulse.

Both paths require (from OpenEMR's FhirObservationVitalsService.php and the
module):
  - category vital-signs and a LOINC code they store;
  - subject Patient/<uuid> and encounter Encounter/<uuid>. The engine opens
    one monitoring encounter per patient per day (POST /fhir/Encounter) and
    remembers it;
  - effectiveDateTime. Each distinct time is its own row, which is why the
    engine sends one reading per window, not every sample;
  - no second reading of the same code, encounter and time. The module
    answers a repeat with the stored reading (200); OpenEMR's vitals path
    refuses it ("already exists"), which the engine also treats as delivered.

Authentication: SMART Backend Services (client_credentials grant with
private_key_jwt). The engine has an RSA key pair; OpenEMR was given only the
public key at registration. For each access token the engine signs a
one-time JWT (RS384, 5 min expiry, unique jti) with the private key. No
password or shared secret exists. OpenEMR runs system-token requests as its
built-in "oe-system" user. Requires Admin > Config > Connectors > "Enable
OpenEMR FHIR System Scopes".

TLS: OpenEMR's certificate is always verified, against settings.openemr_ca_cert.
"""

import base64
import hashlib
import json
import logging
import os
import re
import time
import uuid
from datetime import datetime
from pathlib import Path

import httpx
import jwt
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import rsa

from .. import fhir
from ..config import Settings
from ..registry import TYPES
from ..store import Reading, Store, Trace
from ..tls import client_context
from . import PermanentError

log = logging.getLogger(__name__)

# Only what the engine does: write Encounters and Observations, read which
# wearable is on which patient (DeviceAssociation, from our module), and read
# Patients (only for "sonic-engine openemr patients"). Nothing else, no export.
SCOPES = (
    "api:fhir system/Patient.read system/Encounter.write system/Observation.write"
    " system/DeviceAssociation.read"
)
JWT_BEARER = "urn:ietf:params:oauth:client-assertion-type:jwt-bearer"

_UUID = r"[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}"


class HospitalError(Exception):
    """Temporary or configuration problem; the reading is retried later."""


def _outcome(r: httpx.Response) -> str:
    """The useful part of an error response (OperationOutcome diagnostics)."""
    try:
        body = r.json()
    except ValueError:
        return r.text[:300]
    if isinstance(body, dict) and body.get("resourceType") == "OperationOutcome":
        parts = [
            i.get("diagnostics") or i.get("details", {}).get("text") or i.get("code", "")
            for i in body.get("issue", [])
        ]
        return "; ".join(p for p in parts if p)[:500]
    return str(body)[:500]


def _b64url_uint(n: int) -> str:
    raw = n.to_bytes((n.bit_length() + 7) // 8, "big")
    return base64.urlsafe_b64encode(raw).rstrip(b"=").decode()


def load_or_create_key(path: Path) -> rsa.RSAPrivateKey:
    """The engine's signing key. Created (mode 600) on first use."""
    if path.exists():
        key = serialization.load_pem_private_key(path.read_bytes(), password=None)
        if not isinstance(key, rsa.RSAPrivateKey):
            raise ValueError(f"{path} is not an RSA key (OpenEMR needs RS384)")
        return key
    key = rsa.generate_private_key(public_exponent=65537, key_size=3072)
    pem = key.private_bytes(
        serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8, serialization.NoEncryption()
    )
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(fd, "wb") as f:
        f.write(pem)
    log.info("created signing key %s", path)
    return key


def public_jwk(key: rsa.RSAPrivateKey) -> dict:
    """Public JWK with an RFC 7638 thumbprint as kid."""
    nums = key.public_key().public_numbers()
    core = {"e": _b64url_uint(nums.e), "kty": "RSA", "n": _b64url_uint(nums.n)}
    kid = base64.urlsafe_b64encode(
        hashlib.sha256(json.dumps(core, separators=(",", ":"), sort_keys=True).encode()).digest()
    ).rstrip(b"=").decode()
    return {**core, "kid": kid, "alg": "RS384", "use": "sig"}


def _http(settings: Settings) -> httpx.Client:
    return httpx.Client(verify=client_context(str(settings.openemr_ca_cert)), timeout=20)


def _ms(iso: str) -> int:
    return int(datetime.fromisoformat(iso).timestamp() * 1000)


def _created_id(r: httpx.Response, resource: str) -> str | None:
    try:
        body = r.json()
    except ValueError:
        body = None
    if isinstance(body, dict):
        # FHIR resource: "id". OpenEMR 8.5 answers some FHIR creates with its
        # own record instead: Observation {"uuid": ...}, Encounter {"euuid": ...}.
        for k in ("id", "uuid", "euuid"):
            if isinstance(body.get(k), str) and re.fullmatch(_UUID, body[k]):
                return body[k]
    m = re.search(rf"{resource}/({_UUID})", r.headers.get("location", ""))
    return m.group(1) if m else None


class OpenEMR:
    name = "openemr"

    def __init__(self, settings: Settings, store: Store, client: httpx.Client | None = None):
        self.s = settings
        self.store = store
        self.http = client or _http(settings)
        base = settings.openemr_base_url.rstrip("/")
        self.fhir_url = f"{base}/apis/{settings.openemr_site}/fhir"
        self.token_url = f"{base}/oauth2/{settings.openemr_site}/token"
        self._token: str | None = None
        self._token_expires = 0.0

    # --- auth -----------------------------------------------------------

    def _client_assertion(self) -> str:
        key = load_or_create_key(self.s.openemr_key)
        now = int(time.time())
        cid = self.s.openemr_client_id
        return jwt.encode(
            {
                "iss": cid,
                "sub": cid,
                "aud": self.token_url,
                "iat": now,
                "exp": now + 300,
                "jti": uuid.uuid4().hex,
            },
            key,
            algorithm="RS384",
            headers={"kid": public_jwk(key)["kid"]},
        )

    def _access_token(self) -> str:
        if self._token and time.monotonic() < self._token_expires - 10:
            return self._token
        if not self.s.openemr_client_id:
            raise HospitalError(
                "SONIC_OPENEMR_CLIENT_ID is not set: run 'sonic-engine openemr register'"
            )
        if not self.s.openemr_key.exists():
            raise HospitalError(f"signing key {self.s.openemr_key} is missing (it was made at registration)")
        r = self.http.post(
            self.token_url,
            data={
                "grant_type": "client_credentials",
                "client_assertion_type": JWT_BEARER,
                "client_assertion": self._client_assertion(),
                "scope": SCOPES,
            },
        )
        if r.status_code != 200:
            raise HospitalError(f"OpenEMR token request failed ({r.status_code}): {r.text[:300]}")
        body = r.json()
        self._token = body["access_token"]
        self._token_expires = time.monotonic() + int(body.get("expires_in", 60))
        return self._token

    def request(self, method: str, path: str, **kwargs) -> httpx.Response:
        for attempt in (1, 2):
            r = self.http.request(
                method,
                f"{self.fhir_url}/{path}",
                headers={
                    "Authorization": f"Bearer {self._access_token()}",
                    "Accept": "application/fhir+json",
                },
                **kwargs,
            )
            if r.status_code == 401 and attempt == 1:
                self._token = None  # expired or revoked: log in again once
                continue
            return r
        return r

    # --- writes ---------------------------------------------------------

    def _encounter(self, patient_id: str, t_ms: int) -> str:
        day = fhir.local_day(t_ms)
        existing = self.store.encounter_for(patient_id, day)
        if existing:
            return existing
        enc = fhir.monitoring_encounter(
            patient_id, fhir.local_day_start_ms(t_ms), self.s.openemr_encounter_class
        )
        r = self.request("POST", "Encounter", json=enc)
        if r.status_code not in (200, 201):
            err = f"creating encounter for Patient/{patient_id} failed ({r.status_code}): {_outcome(r)}"
            if r.status_code in (400, 404, 422):
                raise PermanentError(err)
            raise HospitalError(err)
        encounter_id = _created_id(r, "Encounter")
        if not encounter_id:
            raise HospitalError(f"OpenEMR created an encounter but returned no id: {r.text[:300]}")
        self.store.save_encounter(patient_id, day, encounter_id)
        log.info("opened encounter %s for Patient/%s on %s", encounter_id, patient_id, day)
        return encounter_id

    def send(self, reading: Reading) -> str:
        """A summary reading (valueQuantity)."""
        assert reading.patient_id is not None
        if TYPES[reading.type].loinc is None:
            raise PermanentError(f"{reading.type} has no LOINC code to send")
        encounter_id = self._encounter(reading.patient_id, reading.t_ms)
        return self._post(fhir.observation(reading, reading.patient_id, encounter_id))

    def send_trace(self, trace: Trace) -> str:
        """A live trace chunk (valueSampledData). Only our module stores these:
        without it OpenEMR rejects them (400) and they are marked failed."""
        if TYPES[trace.type].loinc is None:
            raise PermanentError(f"{trace.type} has no LOINC code to send")
        encounter_id = self._encounter(trace.patient_id, trace.t0_ms)
        return self._post(fhir.trace_observation(trace, trace.patient_id, encounter_id))

    def _post(self, obs: dict) -> str:
        r = self.request("POST", "Observation", json=obs)
        if r.status_code in (200, 201):
            return _created_id(r, "Observation") or "created"
        detail = _outcome(r)
        if r.status_code == 400 and "already exists" in detail:
            # Sent before (engine restarted between POST and recording it)
            m = re.search(rf"Observation/({_UUID})", detail)
            return m.group(1) if m else "existing"
        if r.status_code in (400, 404, 409, 422):
            raise PermanentError(f"OpenEMR rejected the Observation ({r.status_code}): {detail}")
        raise HospitalError(f"OpenEMR error ({r.status_code}): {detail}")

    # --- reads ------------------------------------------------------------

    def assignments(self) -> list[tuple[str, str, int, int | None]]:
        """Wearable-to-patient associations, made on the patient's Fetal Heart
        Rate card (oe-module-sonic): (serial, patient_id, start_ms, end_ms)."""
        r = self.request("GET", "DeviceAssociation")
        if r.status_code != 200:
            raise HospitalError(f"reading DeviceAssociation failed ({r.status_code}): {_outcome(r)}")
        rows = []
        for entry in r.json().get("entry", []):
            res = entry.get("resource", {})
            ident = res.get("device", {}).get("identifier", {})
            ref = res.get("subject", {}).get("reference", "")
            period = res.get("period", {})
            if ident.get("system") != fhir.DEVICE_ID_SYSTEM or not ref.startswith("Patient/"):
                continue
            rows.append((
                ident["value"],
                ref.split("/", 1)[1],
                _ms(period["start"]),
                _ms(period["end"]) if period.get("end") else None,
            ))
        return rows

    # --- reads (CLI helpers) --------------------------------------------

    def patients(self) -> list[dict]:
        r = self.request("GET", "Patient", params={"_count": 100})
        if r.status_code != 200:
            raise HospitalError(f"listing patients failed ({r.status_code}): {_outcome(r)}")
        out = []
        for e in r.json().get("entry", []):
            p = e["resource"]
            name = (p.get("name") or [{}])[0]
            out.append(
                {
                    "id": p["id"],
                    "name": " ".join([*name.get("given", []), name.get("family", "")]).strip(),
                    "birthDate": p.get("birthDate"),
                }
            )
        return out


def register_client(settings: Settings, client: httpx.Client | None = None) -> dict:
    """Register the engine as a Backend Services client (dynamic client
    registration), creating its signing key if needed. Only the public key
    is sent."""
    http = client or _http(settings)
    key = load_or_create_key(settings.openemr_key)
    base = settings.openemr_base_url.rstrip("/")
    r = http.post(
        f"{base}/oauth2/{settings.openemr_site}/registration",
        json={
            "application_type": "private",
            "client_name": "Sonic Squad integration engine",
            "redirect_uris": ["https://localhost/sonic-engine/unused"],
            "token_endpoint_auth_method": "private_key_jwt",
            "grant_types": ["client_credentials"],
            "jwks": {"keys": [public_jwk(key)]},
            "scope": SCOPES,
        },
    )
    if r.status_code not in (200, 201):
        raise HospitalError(f"registration failed ({r.status_code}): {r.text[:500]}")
    return r.json()

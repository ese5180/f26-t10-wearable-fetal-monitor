"""The OpenEMR connector against a fake OpenEMR that applies the rules its
8.5.0 source applies to Observation writes (see hospital/openemr.py)."""

import json
import uuid

import time

import httpx
import jwt
import pytest

from sonic_engine.hospital import PermanentError
from sonic_engine.hospital.openemr import JWT_BEARER, OpenEMR, register_client
from sonic_engine.store import Reading, Store

WRITABLE = {"8867-4", "8310-5", "9279-1"}
PATIENT = str(uuid.uuid4())


TOKEN_URL = "https://localhost:9300/oauth2/default/token"


class FakeOpenEMR:
    """Registration, client_credentials with private_key_jwt as OpenEMR 8.5
    checks it (JWTClientAuthenticationService.php), and vitals writes."""

    def __init__(self, module: bool = True):
        self.module = module  # emr-demo/oe-module-sonic enabled
        self.clients: dict[str, dict] = {}  # client_id -> registration
        self.seen_jti: set[str] = set()
        self.tokens = 0
        self.encounters: list[dict] = []
        self.vitals: dict[tuple, str] = {}  # (code, encounter, time) -> id
        self.observation_form: dict[tuple, str] = {}  # module: (code, encounter, time) -> id
        self.trace_points: dict[tuple, float] = {}  # module: (code, patient, time) -> value
        self.expire_next = False

    def _token(self, req: httpx.Request) -> httpx.Response:
        form = dict(httpx.QueryParams(req.content.decode()))
        assert form["grant_type"] == "client_credentials"
        assert form["client_assertion_type"] == JWT_BEARER
        assert "system/Observation.write" in form["scope"]
        assertion = form["client_assertion"]
        header = jwt.get_unverified_header(assertion)
        claims = jwt.decode(assertion, options={"verify_signature": False})
        reg = self.clients.get(claims["iss"])
        if reg is None or header["alg"] != "RS384":
            return httpx.Response(401, json={"error": "invalid_client"})
        jwk = next(k for k in reg["jwks"]["keys"] if k["kid"] == header["kid"])
        verified = jwt.decode(
            assertion,
            jwt.PyJWK(jwk).key,
            algorithms=["RS384"],
            audience=TOKEN_URL,
            issuer=claims["iss"],
        )
        assert verified["sub"] == verified["iss"]
        assert verified["exp"] - time.time() <= 24 * 3600
        if verified["jti"] in self.seen_jti:
            return httpx.Response(401, json={"error": "invalid_client", "message": "jti replay"})
        self.seen_jti.add(verified["jti"])
        self.tokens += 1
        return httpx.Response(200, json={"access_token": f"tok{self.tokens}", "expires_in": 60})

    def __call__(self, req: httpx.Request) -> httpx.Response:
        path = req.url.path
        if path.endswith("/oauth2/default/registration"):
            reg = json.loads(req.content)
            assert reg["token_endpoint_auth_method"] == "private_key_jwt"
            assert "d" not in reg["jwks"]["keys"][0], "private key material sent!"
            cid = f"client-{len(self.clients) + 1}"
            self.clients[cid] = reg
            return httpx.Response(201, json={"client_id": cid, **reg})
        if path.endswith("/oauth2/default/token"):
            return self._token(req)
        if path.endswith("/fhir/DeviceAssociation") and req.method == "GET":
            if req.headers.get("authorization") != f"Bearer tok{self.tokens}":
                return httpx.Response(401)
            return httpx.Response(200, json={"resourceType": "Bundle", "type": "searchset", "entry": [
                {"resource": {"resourceType": "DeviceAssociation",
                              "device": {"identifier": {"system": "urn:sonic-squad:device-serial", "value": "7BA7BD6C04540382"}},
                              "subject": {"reference": f"Patient/{PATIENT}"},
                              "period": {"start": "2026-11-28T05:00:00.000Z", "end": "2026-11-28T06:00:00.000Z"}}},
                {"resource": {"resourceType": "DeviceAssociation",
                              "device": {"identifier": {"system": "urn:sonic-squad:device-serial", "value": "7BA7BD6C04540382"}},
                              "subject": {"reference": f"Patient/{PATIENT}"},
                              "period": {"start": "2026-11-28T07:00:00.000Z"}}},
            ]})
        if req.headers.get("authorization") != f"Bearer tok{self.tokens}" or self.expire_next:
            self.expire_next = False
            return httpx.Response(401)
        body = json.loads(req.content)
        if path.endswith("/fhir/Encounter"):
            assert body["subject"]["reference"] == f"Patient/{PATIENT}"
            # Real OpenEMR 8.5 answers with its encounter record, not a FHIR resource
            self.encounters.append(body)
            return httpx.Response(
                201,
                json={"eid": len(self.encounters) + 3, "euuid": str(uuid.uuid4()), "reason": "x", "pc_catid": 5},
            )
        if path.endswith("/fhir/Observation"):
            codes = [c["code"] for c in body["code"]["coding"] if c["system"] == "http://loinc.org"]
            if self.module and "55283-6" in codes and "valueSampledData" in body:
                # oe-module-sonic: live trace points, duplicates ignored
                sd = body["valueSampledData"]
                for i, tok in enumerate(sd["data"].split()):
                    if tok != "E":
                        key = ("55283-6", body["subject"]["reference"], body["effectiveDateTime"], i * sd["period"])
                        self.trace_points.setdefault(key, float(tok))
                return httpx.Response(201, json={"resourceType": "Observation", "id": "trace"})
            if "valueSampledData" in body:
                return self._outcome("Observation.value[x] SampledData is not supported")
            if self.module and "55283-6" in codes:
                # oe-module-sonic: Observation form, labelled; repeat -> 200 same id
                key = ("55283-6", body["encounter"]["reference"], body["effectiveDateTime"])
                if key in self.observation_form:
                    return httpx.Response(200, json={"resourceType": "Observation", "id": self.observation_form[key]})
                self.observation_form[key] = str(uuid.uuid4())
                return httpx.Response(201, json={"resourceType": "Observation", "id": self.observation_form[key]})
            code = next((c for c in codes if c in WRITABLE), None)
            if code is None:
                return self._outcome(f'Observation.code "{codes[0]}" is not a vital sign OpenEMR can store')
            if "encounter" not in body:
                return self._outcome("Observation.encounter must reference an Encounter")
            key = (code, body["encounter"]["reference"], body["effectiveDateTime"])
            if key in self.vitals:
                return self._outcome(
                    f'A "{code}" reading already exists for this encounter at this effectiveDateTime'
                    f" (Observation/{self.vitals[key]}); POST does not overwrite"
                )
            self.vitals[key] = str(uuid.uuid4())
            return httpx.Response(201, json={"uuid": self.vitals[key]})
        return httpx.Response(404)

    @staticmethod
    def _outcome(msg: str) -> httpx.Response:
        return httpx.Response(
            400,
            json={"resourceType": "OperationOutcome", "issue": [{"severity": "error", "code": "invalid", "diagnostics": msg}]},
        )


@pytest.fixture
def fake():
    return FakeOpenEMR()


@pytest.fixture
def emr(settings, fake, tmp_path):
    http = httpx.Client(transport=httpx.MockTransport(fake))
    s = settings.model_copy(update={"openemr_key": tmp_path / "engine-signing.key"})
    reg = register_client(s, http)
    s = s.model_copy(update={"openemr_client_id": reg["client_id"]})
    return OpenEMR(s, Store(tmp_path / "e.db"), http)


def reading(t_ms=1795705800000, type_name="fetal_heart_rate", value=141.4):
    return Reading(f"DEV/{type_name}/{t_ms}", "DEV", type_name, t_ms, value, 12, PATIENT, "pending", 0)


def test_fetal_heart_rate_stored_under_its_own_code(emr, fake):
    obs_id = emr.send(reading())
    assert obs_id in fake.observation_form.values()
    assert fake.vitals == {}  # nothing filed as pulse
    assert len(fake.encounters) == 1


def test_fetal_heart_rate_is_sent_without_a_pulse_coding(emr, fake):
    seen = []
    real = fake.__call__

    def spy(req):
        if req.url.path.endswith("/fhir/Observation"):
            seen.append(json.loads(req.content))
        return real(req)

    emr.http = httpx.Client(transport=httpx.MockTransport(spy))
    emr.send(reading())
    assert [c["code"] for c in seen[0]["code"]["coding"]] == ["55283-6"]


def test_one_encounter_per_patient_per_day(emr, fake):
    emr.send(reading(1795705800000))
    emr.send(reading(1795705860000))
    assert len(fake.encounters) == 1
    emr.send(reading(1795705800000 + 86_400_000))
    assert len(fake.encounters) == 2


def test_resend_counts_as_delivered(emr, fake):
    first = emr.send(reading())
    assert emr.send(reading()) == first
    assert len(fake.observation_form) == 1


def test_resend_of_vitals_path_reading_counts_as_delivered(emr, fake):
    hr = reading(type_name="heart_rate", value=80)
    first = emr.send(hr)
    assert emr.send(hr) == first
    assert len(fake.vitals) == 1


def test_without_module_fetal_heart_rate_is_rejected_not_filed_as_pulse(emr, fake):
    fake.module = False
    with pytest.raises(PermanentError, match="not a vital sign"):
        emr.send(reading())
    assert fake.vitals == {}


def test_device_type_never_sent(emr):
    with pytest.raises(PermanentError, match="no LOINC"):
        emr.send(reading(type_name="ambient_temperature", value=22.0))


def test_expired_token_renewed(emr, fake):
    emr.send(reading())
    fake.expire_next = True
    emr.send(reading(1795705860000))
    assert fake.tokens == 2


def test_signing_key_is_private_file(emr):
    key = emr.s.openemr_key
    assert key.exists() and (key.stat().st_mode & 0o777) == 0o600


def test_each_token_request_is_freshly_signed(emr, fake):
    emr.send(reading())
    emr._token = None
    emr.send(reading(1795705860000))
    assert fake.tokens == 2 and len(fake.seen_jti) == 2


def test_not_registered(settings, tmp_path):
    emr = OpenEMR(settings, Store(tmp_path / "e.db"), httpx.Client(transport=httpx.MockTransport(FakeOpenEMR())))
    with pytest.raises(Exception, match="openemr register"):
        emr.send(reading())


def test_openemr_certificate_is_verified(settings, pki, tmp_path):
    # Against a TLS server whose certificate is not from our server CA,
    # the real (non-mocked) client refuses to connect.
    import ssl
    import socket
    import threading

    from sonic_engine.hospital.openemr import _http

    srv_ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    srv_ctx.load_cert_chain(pki / "gateways" / "OTHERGW.crt", pki / "gateways" / "OTHERGW.key")
    sock = socket.socket()
    sock.bind(("127.0.0.1", 0))
    sock.listen(1)
    port = sock.getsockname()[1]

    def accept():
        conn, _ = sock.accept()
        try:
            srv_ctx.wrap_socket(conn, server_side=True)
        except ssl.SSLError:
            pass
        conn.close()

    threading.Thread(target=accept, daemon=True).start()
    s = settings.model_copy(update={"openemr_ca_cert": pki / "server-ca.crt"})
    with pytest.raises(httpx.ConnectError, match="CERTIFICATE_VERIFY_FAILED"):
        _http(s).get(f"https://127.0.0.1:{port}/")
    sock.close()


def test_encounter_without_usable_id_is_not_recreated_blindly(emr, fake, monkeypatch):
    """If OpenEMR's answer changes shape again, the engine must stop, not loop."""
    real = fake.__call__

    def no_id(req):
        r = real(req)
        if req.url.path.endswith("/fhir/Encounter"):
            return httpx.Response(201, json={"something": "else"})
        return r

    emr.http = httpx.Client(transport=httpx.MockTransport(no_id))
    with pytest.raises(Exception, match="returned no id"):
        emr.send(reading())


def trace(values=(140, None, 142)):
    from sonic_engine.store import Trace

    return Trace("DEV/fetal_heart_rate/trace/1", "DEV", "fetal_heart_rate", 1795705800000, 1000,
                 tuple(values), PATIENT, 0)


def test_trace_stored_by_module(emr, fake):
    emr.send_trace(trace())
    assert sorted(fake.trace_points.values()) == [140.0, 142.0]
    assert fake.observation_form == {}  # trace points aren't summary rows


def test_trace_without_module_rejected(emr, fake):
    fake.module = False
    with pytest.raises(PermanentError):
        emr.send_trace(trace())


def test_assignments_read_from_openemr(emr):
    rows = emr.assignments()
    assert rows == [
        ("7BA7BD6C04540382", PATIENT, 1795842000000, 1795845600000),
        ("7BA7BD6C04540382", PATIENT, 1795849200000, None),
    ]


def test_registration_asks_for_device_association(emr, fake):
    (reg,) = fake.clients.values()
    assert "system/DeviceAssociation.read" in reg["scope"]

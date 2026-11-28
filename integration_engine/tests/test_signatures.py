"""Wearable signatures (SEC 04): only readings signed by the XIAO itself are kept."""

import base64
import copy

import pytest
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from fastapi.testclient import TestClient

from conftest import GATEWAY, OTHER_WEARABLE, WEARABLE, as_gateway
from sonic_engine.app import create_app
from sonic_engine.signing import LABEL, signed_body

# Same bytes as common/fhr_wire/test/host_test.c builds in C
BODY_HEX = "01e8030000009f9f3a9e010000e8030596970000ff"

T0 = 1795705800000


def test_body_matches_the_firmware():
    obs = {"seq": 1000, "t0": 1779100000000, "dt_ms": 1000, "v": [150, 151, None, None, 255]}
    assert signed_body(obs).hex() == BODY_HEX


def sign(pki, serial, obs, key_of=None):
    key = serialization.load_pem_private_key(
        (pki / "wearables" / f"{key_of or serial}.key").read_bytes(), None
    )
    der = key.sign(LABEL + signed_body(obs), ec.ECDSA(hashes.SHA256()))
    return {**obs, "sig": base64.b64encode(der).decode()}


def fhr(seq, values):
    return {"type": "fetal_heart_rate", "seq": seq, "t0": T0 + seq * 1000, "dt_ms": 1000,
            "v": values}


def batch(observations, serial=WEARABLE, batch_seq=1):
    return {
        "schema": 1,
        "batch_id": f"{GATEWAY}-1-{batch_seq}",
        "gateway": {"serial": GATEWAY, "fw": "0.2.0"},
        "sent_at": 0,  # the gateway may not have the time; readings carry the XIAO's
        "devices": [{"serial": serial, "observations": observations}],
    }


@pytest.fixture
def client(settings, hospital, pki):
    settings = settings.model_copy(update={
        "require_signatures": True,
        "wearable_ca": pki / "wearable-ca.crt",
        "wearable_certs_dir": pki / "wearables",
    })
    app = create_app(settings, hospital, run_forwarder=False)
    with TestClient(as_gateway(app, GATEWAY)) as c:
        yield c


def test_signed_readings_accepted(client, pki):
    obs = [sign(pki, WEARABLE, fhr(0, [140, 141, None, 143, 142])),
           sign(pki, WEARABLE, fhr(5, [141, 140, 139, 140, 141]))]
    r = client.post("/v1/ingest", json=batch(obs))
    assert r.status_code == 202
    assert r.json()["accepted"] == 9
    assert r.json()["unverified"] == 0


def test_unsigned_readings_dropped(client):
    r = client.post("/v1/ingest", json=batch([fhr(0, [140, 141, 142, 143, 142])]))
    assert r.status_code == 202  # the rest of a batch still counts; nothing to resend
    assert r.json()["accepted"] == 0
    assert r.json()["unverified"] == 5


def test_changed_reading_dropped(client, pki):
    obs = sign(pki, WEARABLE, fhr(0, [140, 141, 142, 143, 142]))
    obs["v"][2] = 180  # a gateway (or anyone in between) altering a value
    r = client.post("/v1/ingest", json=batch([obs]))
    assert r.json()["accepted"] == 0 and r.json()["unverified"] == 5


def test_changed_time_dropped(client, pki):
    obs = sign(pki, WEARABLE, fhr(0, [140, 141, 142, 143, 142]))
    obs["t0"] += 60_000
    assert client.post("/v1/ingest", json=batch([obs])).json()["unverified"] == 5


def test_another_wearables_signature_dropped(client, pki):
    # Signed, but by a different XIAO's key than the serial it claims to be
    obs = sign(pki, WEARABLE, fhr(0, [140, 141, 142, 143, 142]), key_of=OTHER_WEARABLE)
    assert client.post("/v1/ingest", json=batch([obs])).json()["unverified"] == 5


def test_wearable_without_certificate_dropped(client, pki):
    obs = sign(pki, WEARABLE, fhr(0, [140, 141, 142, 143, 142]))
    r = client.post("/v1/ingest", json=batch([obs], serial="5100000000000001"))
    assert r.json()["accepted"] == 0 and r.json()["unverified"] == 5


def test_resent_readings_stored_once(client, pki):
    """A XIAO resends what wasn't acknowledged (new connection, other gateway):
    a different signature over the same readings, in a different POST."""
    first = sign(pki, WEARABLE, fhr(0, [140, 141, 142, 143, 142]))
    again = sign(pki, WEARABLE, fhr(0, [140, 141, 142, 143, 142]))
    assert first["sig"] != again["sig"]  # ECDSA signatures differ each time
    assert client.post("/v1/ingest", json=batch([first])).json()["accepted"] == 5
    r = client.post("/v1/ingest", json=batch([again], batch_seq=2))
    assert r.status_code == 202
    assert r.json()["accepted"] == 0 and r.json()["duplicates"] == 5


def test_other_types_need_no_signature(client, pki):
    obs = [sign(pki, WEARABLE, fhr(0, [140, 141, 142, 143, 142])),
           {"type": "ambient_temperature", "t": T0, "v": 22.5}]
    assert client.post("/v1/ingest", json=batch(copy.deepcopy(obs))).json()["accepted"] == 6

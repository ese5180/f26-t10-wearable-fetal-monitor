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
BODY_HEX = "02e8030000009f9f3a9e010000e803050196970000ff"

T0 = 1795705800000


def test_body_matches_the_firmware():
    obs = {"seq": 1000, "t0": 1779100000000, "dt_ms": 1000, "v": [150, 151, 0, 0, 255],
           "simulated": True}
    assert signed_body(obs).hex() == BODY_HEX
    # The flags byte is signed: the same readings as measured are other bytes
    assert signed_body({**obs, "simulated": False}).hex() == BODY_HEX[:32] + "00" + BODY_HEX[34:]


def test_not_a_xiao_batch():
    obs = {"seq": 1000, "t0": 1779100000000, "dt_ms": 1000, "v": [150, 151, 0, 0, 255],
           "simulated": False}
    assert signed_body({k: v for k, v in obs.items() if k != "simulated"}) is None
    assert signed_body({**obs, "v": [150, None, 0, 0, 255]}) is None


def test_simulated_flag_cannot_be_changed(client, pki):
    obs = sign(pki, WEARABLE, fhr(0, [140, 141, 142, 143, 142], simulated=True))
    r = client.post("/v1/ingest", json=batch([{**obs, "simulated": False}]))
    assert r.json()["accepted"] == 0
    assert r.json()["unverified"] == 5


def sign(pki, serial, obs, key_of=None):
    key = serialization.load_pem_private_key(
        (pki / "wearables" / f"{key_of or serial}.key").read_bytes(), None
    )
    der = key.sign(LABEL + signed_body(obs), ec.ECDSA(hashes.SHA256()))
    return {**obs, "sig": base64.b64encode(der).decode()}


def fhr(seq, values, simulated=False):
    return {"type": "fetal_heart_rate", "seq": seq, "t0": T0 + seq * 1000, "dt_ms": 1000,
            "v": values, "simulated": simulated}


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
    obs = [sign(pki, WEARABLE, fhr(0, [140, 141, 0, 143, 142])),
           sign(pki, WEARABLE, fhr(5, [141, 140, 139, 140, 141]))]
    r = client.post("/v1/ingest", json=batch(obs))
    assert r.status_code == 202
    assert r.json()["accepted"] == 10  # 0 (no heart rate detected) is a value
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


def test_wearable_without_certificate_held(client, pki):
    # Signed, but no certificate for this serial anywhere yet: kept, not stored
    obs = sign(pki, WEARABLE, fhr(0, [140, 141, 142, 143, 142]))
    r = client.post("/v1/ingest", json=batch([obs], serial="5100000000000001"))
    assert r.json()["accepted"] == 0 and r.json()["held"] == 1 and r.json()["unverified"] == 0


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


# --- Certificates forwarded by the gateway (POST /v1/wearables) -------------


@pytest.fixture
def bare(settings, hospital, pki, tmp_path):
    """An engine that knows the wearable CA but no wearable certificates."""
    settings = settings.model_copy(update={
        "require_signatures": True,
        "wearable_ca": pki / "wearable-ca.crt",
        "wearable_certs_dir": tmp_path / "no-certs",
    })
    app = create_app(settings, hospital, run_forwarder=False)
    with TestClient(as_gateway(app, GATEWAY)) as c:
        c.store = app.state.store
        yield c


def cert_b64(path):
    from cryptography import x509

    cert = x509.load_pem_x509_certificate(path.read_bytes())
    return base64.b64encode(cert.public_bytes(serialization.Encoding.DER)).decode()


def register(client, pki, serial, cert_of=None):
    path = pki / "wearables" / f"{cert_of or serial}.crt"
    return client.post("/v1/wearables", json={"serial": serial, "cert": cert_b64(path)})


def test_readings_held_until_certificate_arrives(bare, pki):
    obs = [sign(pki, WEARABLE, fhr(0, [140, 141, 142, 143, 142])),
           sign(pki, WEARABLE, fhr(5, [141, 140, 139, 140, 141]))]
    r = bare.post("/v1/ingest", json=batch(obs))
    assert r.status_code == 202
    assert r.json()["accepted"] == 0 and r.json()["held"] == 2
    r = register(bare, pki, WEARABLE)
    assert r.status_code == 200
    assert r.json() == {"serial": WEARABLE, "new": True, "released": 10, "unverified": 0}
    assert bare.store.held_count() == 0


def test_registered_certificate_used_for_later_batches(bare, pki):
    assert register(bare, pki, WEARABLE).json()["new"] is True
    assert register(bare, pki, WEARABLE).json()["new"] is False  # every connection resends it
    obs = sign(pki, WEARABLE, fhr(0, [140, 141, 142, 143, 142]))
    assert bare.post("/v1/ingest", json=batch([obs])).json()["accepted"] == 5


def test_held_readings_with_bad_signatures_dropped_on_release(bare, pki):
    obs = sign(pki, WEARABLE, fhr(0, [140, 141, 142, 143, 142]))
    obs["v"][0] = 200  # altered on the way
    assert bare.post("/v1/ingest", json=batch([obs])).json()["held"] == 1
    r = register(bare, pki, WEARABLE).json()
    assert r["released"] == 0 and r["unverified"] == 5


def test_certificate_for_another_serial_refused(bare, pki):
    r = register(bare, pki, WEARABLE, cert_of=OTHER_WEARABLE)
    assert r.status_code == 422


def test_certificate_from_another_ca_refused(bare, pki):
    path = pki / "gateways" / f"{GATEWAY}.crt"  # a real certificate, wrong CA
    r = bare.post("/v1/wearables", json={"serial": GATEWAY, "cert": cert_b64(path)})
    assert r.status_code == 422


def test_garbage_certificate_refused(bare):
    assert bare.post("/v1/wearables", json={"serial": WEARABLE, "cert": "not base64!"}).status_code == 422
    assert bare.post("/v1/wearables", json={"serial": WEARABLE, "cert": "AAAA"}).status_code == 422
    assert bare.post("/v1/wearables", json={"cert": "AAAA"}).status_code == 422


def test_registration_needs_a_gateway_certificate(settings, hospital, pki):
    app = create_app(settings, hospital, run_forwarder=False)
    with TestClient(app) as c:  # no TLS client identity
        r = c.post("/v1/wearables", json={"serial": WEARABLE, "cert": cert_b64(pki / "wearables" / f"{WEARABLE}.crt")})
    assert r.status_code == 401


def test_held_readings_expire(bare, pki):
    obs = sign(pki, WEARABLE, fhr(0, [140, 141, 142, 143, 142]))
    bare.post("/v1/ingest", json=batch([obs]))
    assert bare.store.held_count() == 1
    bare.store.expire_held(10**15)
    assert bare.store.held_count() == 0


def test_resent_batch_not_held_twice(bare, pki):
    obs = sign(pki, WEARABLE, fhr(0, [140, 141, 142, 143, 142]))
    bare.post("/v1/ingest", json=batch([obs]))
    assert bare.post("/v1/ingest", json=batch([obs])).json()["held"] == 0  # same batch_id
    assert bare.store.held_count() == 1

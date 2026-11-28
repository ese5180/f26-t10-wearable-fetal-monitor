"""POST /v1/ingest follows the contract's responses (contract/README.md)."""

from fastapi.testclient import TestClient

from conftest import as_gateway


def test_example_batch_accepted(client, batch):
    r = client.post("/v1/ingest", json=batch)
    assert r.status_code == 202
    body = r.json()
    # 12 + 12 heart rate slots, one null; one temperature
    assert body["accepted"] == 24
    assert body["dropped"] == 1
    assert body["duplicates"] == 0
    assert body["unknown_types"] == []


def test_same_batch_twice_changes_nothing(client, batch):
    assert client.post("/v1/ingest", json=batch).status_code == 202
    r = client.post("/v1/ingest", json=batch)
    assert r.status_code == 200
    assert r.json()["accepted"] == 0
    assert r.json()["duplicates"] == 24


def test_same_values_in_new_batch_stored_once(client, batch):
    client.post("/v1/ingest", json=batch)
    batch["batch_id"] = "F4CE36A0B1C2-4-1"  # gateway rebooted and resent
    r = client.post("/v1/ingest", json=batch)
    assert r.status_code == 202
    assert r.json()["accepted"] == 0
    assert r.json()["duplicates"] == 24


def test_no_client_certificate_is_401(app, batch):
    with TestClient(app) as c:  # no TLS client identity
        assert c.post("/v1/ingest", json=batch).status_code == 401


def test_gateway_cannot_send_as_another(app, batch):
    with TestClient(as_gateway(app, "OTHERGW")) as c:
        r = c.post("/v1/ingest", json=batch)
    assert r.status_code == 403


def test_batch_id_must_be_the_gateways_own(client, batch):
    batch["batch_id"] = "OTHERGW-1-1"  # would block OTHERGW's real batch 1
    assert client.post("/v1/ingest", json=batch).status_code == 403


def test_invalid_batch_is_422(client, batch):
    batch["devices"][0]["observations"][0]["t0"] //= 1000  # seconds, not ms
    r = client.post("/v1/ingest", json=batch)
    assert r.status_code == 422
    assert "devices/0/observations/0" in r.json()["error"]


def test_not_json_is_400(client):
    r = client.post("/v1/ingest", content=b"{nope", headers={"Content-Type": "application/json"})
    assert r.status_code == 400


def test_too_large_is_413(client):
    r = client.post("/v1/ingest", content=b"x" * 20_000)
    assert r.status_code == 413


def test_unknown_type_kept_and_reported(client, batch):
    batch["devices"][0]["observations"].append({"type": "spo2", "t": 1795705830000, "v": 98})
    r = client.post("/v1/ingest", json=batch)
    assert r.status_code == 202
    assert r.json()["unknown_types"] == ["spo2"]
    assert r.json()["accepted"] == 25


def test_out_of_range_dropped(client, batch):
    batch["devices"][1]["observations"][0]["v"][0] = 400  # not a fetal heart rate
    r = client.post("/v1/ingest", json=batch)
    assert r.json()["dropped"] == 2


def test_devices_recorded(client, app, batch):
    client.post("/v1/ingest", json=batch)
    devices = app.state.store.devices()
    assert [d["serial"] for d in devices] == ["ZXB0F3A91C4D77E2", "ZXB0F3A91C4D8812"]
    assert devices[0]["latest"]["ambient_temperature"]["v"] == 22.4
    assert devices[0]["patient_id"] is None

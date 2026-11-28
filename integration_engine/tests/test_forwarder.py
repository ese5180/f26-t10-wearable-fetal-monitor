"""Samples -> readings -> hospital, with assignment, retries and rejections."""

from sonic_engine.forwarder import Forwarder
from sonic_engine.hospital import PermanentError

T0 = 1795705800000  # the example batch's first heart rate value (a window start)
DEV = "ZXB0F3A91C4D77E2"


def forwarder(app, hospital, settings, now):
    return Forwarder(settings, app.state.store, hospital, clock=lambda: now[0])


def test_readings_held_until_assigned_then_sent(client, app, hospital, settings, batch):
    client.post("/v1/ingest", json=batch)
    now = [T0 + 60_000 + 90_000]  # window [T0, T0+60 s) plus grace has passed
    fw = forwarder(app, hospital, settings, now)

    assert fw.tick()["closed"] == 2  # one heart rate reading per device
    assert hospital.sent == []  # nobody assigned: held, ambient temperature never sent

    app.state.store.assign(DEV, "patient-a", now[0])
    fw.tick()
    assert len(hospital.sent) == 1
    r = hospital.sent[0]
    assert (r.device_serial, r.type, r.t_ms, r.patient_id) == (DEV, "fetal_heart_rate", T0, "patient-a")
    # median of 92 93 95 96 98 99 101 100 99 97 96 (null skipped)
    assert r.value == 97
    assert r.samples == 11

    fw.tick()
    assert len(hospital.sent) == 1  # not sent again


def test_window_not_closed_before_grace(client, app, hospital, settings, batch):
    client.post("/v1/ingest", json=batch)
    fw = forwarder(app, hospital, settings, [T0 + 60_000 + 89_000])
    assert fw.tick()["closed"] == 0


def test_temporary_error_retried_with_backoff(client, app, hospital, settings, batch):
    client.post("/v1/ingest", json=batch)
    app.state.store.assign(DEV, "patient-a", 0)
    now = [T0 + 150_000]
    fw = forwarder(app, hospital, settings, now)

    hospital.fail = ConnectionError("hospital down")
    assert fw.tick()["retry"] == 1
    hospital.fail = None
    now[0] += 10_000
    assert fw.tick()["sent"] == 0  # still backing off (30 s)
    now[0] += 30_000
    assert fw.tick()["sent"] == 1


def test_permanent_error_marks_failed(client, app, hospital, settings, batch):
    client.post("/v1/ingest", json=batch)
    app.state.store.assign(DEV, "patient-a", 0)
    fw = forwarder(app, hospital, settings, [T0 + 150_000])
    hospital.fail = PermanentError("bad code")
    assert fw.tick()["failed"] == 1
    hospital.fail = None
    assert fw.tick()["sent"] == 0
    assert app.state.store.retry_failed() == 1
    assert fw.tick()["sent"] == 1


def test_late_sample_joins_existing_reading(client, app, hospital, settings, batch):
    client.post("/v1/ingest", json=batch)
    app.state.store.assign(DEV, "patient-a", 0)
    fw = forwarder(app, hospital, settings, [T0 + 150_000])
    fw.tick()
    batch["batch_id"] = "F4CE36A0B1C2-3-129"
    batch["devices"] = [batch["devices"][0]]
    batch["devices"][0]["observations"] = [{"type": "fetal_heart_rate", "t": T0 + 22_000, "v": 150}]
    client.post("/v1/ingest", json=batch)
    assert fw.tick()["closed"] == 0
    assert len(hospital.sent) == 1


def test_reassign_splits_by_time(app, hospital, settings):
    store = app.state.store
    store.assign(DEV, "patient-a", now_ms=0)
    start, _ = store.assign(DEV, "patient-b", now_ms=T0 + 60_000)
    assert start == T0 + 60_000
    from sonic_engine.store import Sample

    store.ingest(
        "b-1-1",
        "gw",
        [(DEV, None)],
        [Sample(DEV, "fetal_heart_rate", T0 + 5_000, 140, True), Sample(DEV, "fetal_heart_rate", T0 + 65_000, 141, True)],
        1,
        T0,
    )
    forwarder(app, hospital, settings, [T0 + 300_000]).tick()
    assert sorted((r.t_ms, r.patient_id) for r in hospital.sent) == [(T0, "patient-a"), (T0 + 60_000, "patient-b")]


def test_temporary_error_pauses_all_sending(client, app, hospital, settings, batch):
    """After a temporary error no other reading is tried until the pause ends:
    a failed send can have side effects in the hospital (e.g. an encounter
    created but not recorded), so retrying the next reading every few
    seconds would repeat them."""
    client.post("/v1/ingest", json=batch)
    app.state.store.assign(DEV, "patient-a", 0)
    app.state.store.assign("ZXB0F3A91C4D8812", "patient-b", 0)
    now = [T0 + 150_000]
    fw = forwarder(app, hospital, settings, now)

    calls = []

    class Flaky:
        name = "flaky"

        def send(self, reading):
            calls.append(reading.key)
            raise ConnectionError("down")

        send_trace = send

    fw.hospital = Flaky()
    fw.tick()
    for _ in range(5):  # 25 s of 5 s ticks
        now[0] += 5_000
        fw.tick()
    assert len(calls) == 1
    now[0] += 10_000  # 35 s: pause (30 s) over
    fw.tick()
    assert len(calls) == 2
    now[0] += 30_000  # second pause is 60 s
    fw.tick()
    assert len(calls) == 2


def test_requeue_sent_sends_again(client, app, hospital, settings, batch):
    client.post("/v1/ingest", json=batch)
    app.state.store.assign(DEV, "patient-a", 0)
    fw = forwarder(app, hospital, settings, [T0 + 150_000])
    fw.tick()
    assert app.state.store.requeue_sent("fetal_heart_rate") == 1
    assert app.state.store.requeue_sent("ambient_temperature") == 0
    fw.tick()
    assert len(hospital.sent) == 2 and hospital.sent[0].key == hospital.sent[1].key

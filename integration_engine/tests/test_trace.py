"""The live trace: series samples forwarded as they arrive, unaveraged."""

import sqlite3

from sonic_engine import fhir
from sonic_engine.forwarder import Forwarder
from sonic_engine.store import Sample, Store

DEV = "ZXB0F3A91C4D77E2"
T0 = 1795705800000


def batch_1s(batch, values, t0=T0, batch_id="F4CE36A0B1C2-3-200"):
    """One device, a 1 s series (what the gateway sends every 10 s)."""
    batch["batch_id"] = batch_id
    batch["devices"] = [
        {"serial": DEV, "observations": [{"type": "fetal_heart_rate", "t0": t0, "dt_ms": 1000, "v": values}]}
    ]
    return batch


def fw(app, hospital, settings, now):
    return Forwarder(settings, app.state.store, hospital, clock=lambda: now)


def test_trace_sent_at_once_unaveraged_with_gaps(client, app, hospital, settings, batch):
    app.state.store.assign(DEV, "patient-a", 0)
    client.post("/v1/ingest", json=batch_1s(batch, [140, 141, None, 143, 150, 139, 140, 141, 142, 140]))
    # 2 s after the batch: no 90 s grace for the trace
    result = fw(app, hospital, settings, T0 + 12_000).tick()
    assert result["traced"] == 1
    trace = hospital.traces[0]
    assert (trace.t0_ms, trace.dt_ms, trace.patient_id) == (T0, 1000, "patient-a")
    assert trace.values == (140, 141, None, 143, 150, 139, 140, 141, 142, 140)
    # the minute's summary isn't due yet
    assert hospital.sent == []


def test_held_until_assigned(client, app, hospital, settings, batch):
    client.post("/v1/ingest", json=batch_1s(batch, [140] * 10))
    f = fw(app, hospital, settings, T0 + 12_000)
    assert f.tick()["traced"] == 0
    app.state.store.assign(DEV, "patient-a", 0)
    assert f.tick()["traced"] == 1


def test_resent_batch_makes_no_second_trace(client, app, hospital, settings, batch):
    app.state.store.assign(DEV, "patient-a", 0)
    client.post("/v1/ingest", json=batch_1s(batch, [140] * 10))
    f = fw(app, hospital, settings, T0 + 12_000)
    f.tick()
    client.post("/v1/ingest", json=batch_1s(batch, [140] * 10, batch_id="F4CE36A0B1C2-4-1"))
    f.tick()
    assert len(hospital.traces) == 1


def test_long_series_split_into_chunks(app, hospital, settings):
    store: Store = app.state.store
    store.assign(DEV, "patient-a", 0)
    samples = [Sample(DEV, "fetal_heart_rate", T0 + i * 1000, 140, True, 1000) for i in range(150)]
    store.ingest("b-1-1", "gw", [(DEV, None)], samples, 1, T0)
    fw(app, hospital, settings, T0 + 200_000).tick()
    assert [len(t.values) for t in sorted(hospital.traces, key=lambda t: t.t0_ms)] == [60, 60, 30]
    assert [t.t0_ms for t in hospital.traces] == [T0 + 120_000, T0 + 60_000, T0]  # newest first


def test_single_values_are_not_traced(app, hospital, settings):
    store: Store = app.state.store
    store.assign(DEV, "patient-a", 0)
    store.ingest("b-1-1", "gw", [(DEV, None)], [Sample(DEV, "fetal_heart_rate", T0, 140, True)], 1, T0)
    assert store.make_traces(60) == 0


def test_traces_go_before_summaries(client, app, hospital, settings, batch):
    order = []
    hospital.send = lambda r: order.append("summary") or "s"
    hospital.send_trace = lambda t: order.append("trace") or "t"
    app.state.store.assign(DEV, "patient-a", 0)
    client.post("/v1/ingest", json=batch_1s(batch, [140] * 60))
    fw(app, hospital, settings, T0 + 60_000 + settings.window_grace_s * 1000).tick()
    assert order == ["trace", "summary"]


def test_trace_observation_is_sampled_data():
    from sonic_engine.store import Trace

    obs = fhir.trace_observation(
        Trace("k", DEV, "fetal_heart_rate", T0, 1000, (140.4, None, 141.6), "p", 0), "p", "e"
    )
    sd = obs["valueSampledData"]
    assert sd["period"] == 1000 and sd["dimensions"] == 1 and sd["origin"]["code"] == "/min"
    assert sd["data"] == "140 E 142"
    assert obs["code"]["coding"][0]["code"] == "55283-6"
    assert obs["encounter"] == {"reference": "Encounter/e"}


def test_database_from_before_traces_is_upgraded(tmp_path):
    path = tmp_path / "old.db"
    c = sqlite3.connect(path)
    c.execute(
        "CREATE TABLE samples (key TEXT PRIMARY KEY, device_serial TEXT NOT NULL, type TEXT NOT NULL,"
        " t_ms INTEGER NOT NULL, value REAL NOT NULL, forward INTEGER NOT NULL, reading_key TEXT)"
    )
    c.execute("INSERT INTO samples VALUES ('a/b/1', 'a', 'fetal_heart_rate', 1, 140, 1, NULL)")
    c.commit()
    c.close()
    store = Store(path)
    assert store.make_traces(60) == 0  # old samples have no interval: not traced
    cols = {r[1] for r in sqlite3.connect(path).execute("PRAGMA table_info(samples)")}
    assert {"dt_ms", "trace_key"} <= cols


def test_newest_trace_forwarded_first(app, hospital, settings):
    """After a gap, the current heart rate reaches the hospital before the
    backlog that fills the gap in (the XIAO sends live data first, too)."""
    store: Store = app.state.store
    store.assign(DEV, "patient-a", 0)
    old = [Sample(DEV, "fetal_heart_rate", T0 + i * 1000, 140, True, 1000) for i in range(5)]
    new = [Sample(DEV, "fetal_heart_rate", T0 + 600_000 + i * 1000, 150, True, 1000) for i in range(5)]
    store.ingest("b-1-1", "gw", [(DEV, None)], new + old, 2, T0)
    store.make_traces(60)
    assert store.due_traces(T0 + 700_000, limit=1)[0].t0_ms == T0 + 600_000


def test_zero_shown_in_trace_but_not_in_summary(client, app, hospital, settings, batch):
    """0 = no fetal heart rate detected: in the live trace as 0, left out of
    the minute's median. Low (bradycardic) values are kept in both."""
    app.state.store.assign(DEV, "patient-a", 0)
    client.post("/v1/ingest", json=batch_1s(batch, [0, 0, 40, 42, 0, 44, 0, 0, 0, 46]))
    f = fw(app, hospital, settings, T0 + 60_000 + 90_000)
    f.tick()
    assert hospital.traces[0].values == (0, 0, 40, 42, 0, 44, 0, 0, 0, 46)
    assert fhir.trace_observation(hospital.traces[0], "p")["valueSampledData"]["data"].startswith("0 0 40")
    [r] = hospital.sent
    assert (r.value, r.samples) == (43, 4)  # median of 40 42 44 46


def test_window_of_only_zeros_makes_no_reading(client, app, hospital, settings, batch):
    app.state.store.assign(DEV, "patient-a", 0)
    client.post("/v1/ingest", json=batch_1s(batch, [0] * 10))
    f = fw(app, hospital, settings, T0 + 60_000 + 90_000)
    result = f.tick()
    assert result["closed"] == 0
    assert hospital.traces[0].values == (0,) * 10
    assert hospital.sent == []
    # A non-zero value arriving late for that minute still makes its reading
    client.post("/v1/ingest", json=batch_1s(batch, [141], t0=T0 + 30_000, batch_id="F4CE36A0B1C2-3-201"))
    f.tick()
    [r] = hospital.sent
    assert (r.t_ms, r.value, r.samples) == (T0, 141, 1)


def test_simulated_kept_apart_and_labelled(client, app, hospital, settings, batch):
    """A XIAO switched to its simulator mid-minute: the live trace and the
    summary each split into measured and simulated, and the simulated ones
    are labelled as test data in FHIR."""
    app.state.store.assign(DEV, "patient-a", 0)
    measured = batch_1s(batch, [140, 141, 142, 143, 144])
    client.post("/v1/ingest", json=measured)
    sim = batch_1s(batch, [150, 151, 152, 153, 154], t0=T0 + 5_000, batch_id="F4CE36A0B1C2-3-201")
    sim["devices"][0]["observations"][0]["simulated"] = True
    client.post("/v1/ingest", json=sim)
    fw(app, hospital, settings, T0 + 60_000 + 90_000).tick()

    traces = sorted(hospital.traces, key=lambda t: t.t0_ms)
    assert [(t.t0_ms, t.simulated, t.values) for t in traces] == [
        (T0, False, (140, 141, 142, 143, 144)),
        (T0 + 5_000, True, (150, 151, 152, 153, 154)),
    ]
    readings = sorted(hospital.sent, key=lambda r: r.simulated)
    assert [(r.key, r.value, r.simulated) for r in readings] == [
        (f"{DEV}/fetal_heart_rate/{T0}", 142, False),
        (f"{DEV}/fetal_heart_rate/{T0}/simulated", 152, True),
    ]

    real, fake = (fhir.observation(r, "p") for r in readings)
    assert "meta" not in real and "note" not in real
    assert fake["meta"]["security"][0]["code"] == "HTEST"
    assert fake["note"][0]["text"] == fhir.SIMULATED_NOTE
    assert fhir.trace_observation(traces[1], "p")["meta"]["security"][0]["code"] == "HTEST"
    assert "meta" not in fhir.trace_observation(traces[0], "p")


def test_old_database_gets_simulated_columns(tmp_path):
    path = tmp_path / "old.db"
    with sqlite3.connect(path) as c:
        c.execute("CREATE TABLE samples (key TEXT PRIMARY KEY, device_serial TEXT NOT NULL,"
                  " type TEXT NOT NULL, t_ms INTEGER NOT NULL, value REAL NOT NULL,"
                  " forward INTEGER NOT NULL, reading_key TEXT, dt_ms INTEGER, trace_key TEXT)")
        c.execute("INSERT INTO samples VALUES ('k', 'D', 'fetal_heart_rate', 1, 140, 1, NULL, 1000, NULL)")
    Store(path)
    with sqlite3.connect(path) as c:
        assert c.execute("SELECT simulated FROM samples").fetchone() == (0,)

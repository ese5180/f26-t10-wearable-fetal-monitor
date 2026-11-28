"""Wearable-to-patient associations synced from the hospital (OpenEMR's
Fetal Heart Rate card), not kept by the engine."""

from sonic_engine.forwarder import Forwarder

DEV = "ZXB0F3A91C4D77E2"
T0 = 1795705800000


class SyncingHospital:
    """Fake hospital that also serves associations."""

    name = "syncing"

    def __init__(self):
        self.rows = []
        self.fail = None
        self.calls = 0
        self.sent, self.traces = [], []

    def assignments(self):
        self.calls += 1
        if self.fail:
            raise self.fail
        return list(self.rows)

    def send(self, reading):
        self.sent.append(reading)
        return "s"

    def send_trace(self, trace):
        self.traces.append(trace)
        return "t"


def fw(app, settings, hospital, now):
    return Forwarder(settings, app.state.store, hospital, clock=lambda: now[0])


def test_held_until_linked_in_hospital(client, app, settings, batch):
    client.post("/v1/ingest", json=batch)
    h = SyncingHospital()
    now = [T0 + 150_000]
    f = fw(app, settings, h, now)
    f.tick()
    assert h.sent == []  # nobody linked: held

    h.rows = [(DEV, "patient-a", 0, None)]  # nurse links it on the card
    now[0] += 15_000
    f.tick()
    assert [r.patient_id for r in h.sent] == ["patient-a"]


def test_unlink_period_respected(app, settings):
    store = app.state.store
    # Worn by A until T0+60 s, then by B
    store.replace_assignments([(DEV, "A", 0, T0 + 60_000), (DEV, "B", T0 + 60_000, None)])
    from sonic_engine.store import Sample

    store.ingest("g-1-1", "gw", [(DEV, None)], [
        Sample(DEV, "fetal_heart_rate", T0 + 5_000, 140, True, 1000),
        Sample(DEV, "fetal_heart_rate", T0 + 65_000, 141, True, 1000),
    ], 1, T0)
    h = SyncingHospital()
    h.rows = [(DEV, "A", 0, T0 + 60_000), (DEV, "B", T0 + 60_000, None)]
    fw(app, settings, h, [T0 + 300_000]).tick()
    assert sorted((r.t_ms, r.patient_id) for r in h.sent) == [(T0, "A"), (T0 + 60_000, "B")]
    assert sorted(t.patient_id for t in h.traces) == ["A", "B"]


def test_sync_interval_and_outage_keeps_last_copy(client, app, settings, batch):
    h = SyncingHospital()
    h.rows = [(DEV, "patient-a", 0, None)]
    now = [T0]
    f = fw(app, settings, h, now)
    f.tick()
    now[0] += 5_000
    f.tick()
    assert h.calls == 1  # every 15 s, not every tick
    h.fail = ConnectionError("OpenEMR down")
    now[0] += 15_000
    f.tick()
    client.post("/v1/ingest", json=batch)
    now[0] = T0 + 150_000 + 15_000
    f.tick()
    # still linked from the last good sync
    assert [r.patient_id for r in h.sent] == ["patient-a"]

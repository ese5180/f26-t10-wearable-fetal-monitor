import copy
import json
import shutil
import subprocess

import pytest
from fastapi.testclient import TestClient

from sonic_engine.app import create_app
from sonic_engine.config import REPO_ROOT, Settings

EXAMPLE = json.loads((REPO_ROOT / "contract" / "examples" / "batch.json").read_text())
GATEWAY = EXAMPLE["gateway"]["serial"]
WEARABLE = "7BA7BD6C04540382"
OTHER_WEARABLE = "0123456789ABCDEF"


class FakeHospital:
    """Records what it was sent; can be told to fail."""

    name = "fake"

    def __init__(self):
        self.sent = []  # summary readings
        self.traces = []
        self.fail: Exception | None = None  # summaries
        self.fail_trace: Exception | None = None

    def send(self, reading):
        if self.fail:
            raise self.fail
        self.sent.append(reading)
        return f"obs-{len(self.sent)}"

    def send_trace(self, trace):
        if self.fail_trace:
            raise self.fail_trace
        self.traces.append(trace)
        return f"trace-{len(self.traces)}"


def as_gateway(app, cn):
    """The app as if every request came over mutual TLS with a certificate
    for gateway `cn` (what ClientCertH11Protocol does; see test_tls.py)."""

    async def wrapped(scope, receive, send):
        if scope["type"] == "http" and cn is not None:
            scope.setdefault("extensions", {})["tls"] = {"client_cn": cn}
        await app(scope, receive, send)

    return wrapped


@pytest.fixture
def settings(tmp_path):
    return Settings(
        _env_file=None,
        db_path=tmp_path / "engine.db",
        reading_interval_s=60,
        window_grace_s=90,
        # The example batch is unsigned; test_signatures.py turns this on
        require_signatures=False,
    )


@pytest.fixture
def hospital():
    return FakeHospital()


@pytest.fixture
def app(settings, hospital):
    return create_app(settings, hospital, run_forwarder=False)


@pytest.fixture
def client(app):
    with TestClient(as_gateway(app, GATEWAY)) as c:
        yield c


@pytest.fixture
def batch():
    return copy.deepcopy(EXAMPLE)


@pytest.fixture(scope="session")
def pki(tmp_path_factory):
    """A fresh dev PKI made by the real pki/make-certs.sh."""
    if shutil.which("openssl") is None:
        pytest.skip("openssl not installed")
    d = tmp_path_factory.mktemp("pki")
    script = d / "make-certs.sh"
    shutil.copy(REPO_ROOT / "pki" / "make-certs.sh", script)
    for args in (["init"], ["gateway", GATEWAY], ["gateway", "OTHERGW"],
                 ["wearable", WEARABLE], ["wearable", OTHER_WEARABLE]):
        subprocess.run(["bash", str(script), *args], check=True, capture_output=True)
    return d / "out"

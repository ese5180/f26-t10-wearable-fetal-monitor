"""Mutual TLS against the real server setup: uvicorn with the same TLS
options and protocol class as `sonic-engine serve`, certificates from the
real pki/make-certs.sh."""

import socket
import ssl
import subprocess
import threading
import time

import httpx
import pytest
import uvicorn

from conftest import GATEWAY
from sonic_engine.app import create_app
from sonic_engine.tls import ClientCertH11Protocol, client_context


@pytest.fixture
def server(settings, hospital, pki):
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]
    config = uvicorn.Config(
        create_app(settings, hospital, run_forwarder=False),
        host="127.0.0.1",
        port=port,
        log_level="warning",
        http=ClientCertH11Protocol,
        ssl_certfile=str(pki / "engine.crt"),
        ssl_keyfile=str(pki / "engine.key"),
        ssl_ca_certs=str(pki / "gateway-ca.crt"),
        ssl_cert_reqs=ssl.CERT_REQUIRED,
    )
    srv = uvicorn.Server(config)
    t = threading.Thread(target=srv.run, daemon=True)
    t.start()
    for _ in range(100):
        if srv.started:
            break
        time.sleep(0.05)
    yield f"https://localhost:{port}/v1/ingest"
    srv.should_exit = True
    t.join(5)


def post(url, ctx, batch):
    with httpx.Client(verify=ctx, timeout=5) as c:
        return c.post(url, json=batch)


def test_gateway_with_its_certificate_accepted(server, pki, batch):
    ctx = client_context(str(pki / "server-ca.crt"), str(pki / f"gateways/{GATEWAY}.crt"), str(pki / f"gateways/{GATEWAY}.key"))
    assert post(server, ctx, batch).status_code == 202


def test_no_client_certificate_refused_in_handshake(server, pki, batch):
    with pytest.raises(httpx.HTTPError):
        post(server, client_context(str(pki / "server-ca.crt")), batch)


def test_certificate_from_wrong_ca_refused(server, pki, batch, tmp_path):
    # A self-made "gateway" certificate not signed by the gateway CA
    key, crt = tmp_path / "rogue.key", tmp_path / "rogue.crt"
    subprocess.run(
        ["openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256", "-nodes",
         "-keyout", key, "-out", crt, "-days", "1", "-subj", f"/CN={GATEWAY}"],
        check=True, capture_output=True,
    )
    with pytest.raises(httpx.HTTPError):
        post(server, client_context(str(pki / "server-ca.crt"), str(crt), str(key)), batch)


def test_server_certificate_as_client_certificate_refused(server, pki, batch):
    # The engine's own (server CA) certificate is not a gateway certificate
    ctx = client_context(str(pki / "server-ca.crt"), str(pki / "engine.crt"), str(pki / "engine.key"))
    with pytest.raises(httpx.HTTPError):
        post(server, ctx, batch)


def test_other_gateway_cannot_send_as_this_one(server, pki, batch):
    ctx = client_context(str(pki / "server-ca.crt"), str(pki / "gateways/OTHERGW.crt"), str(pki / "gateways/OTHERGW.key"))
    assert post(server, ctx, batch).status_code == 403


def test_gateway_rejects_engine_not_signed_by_server_ca(server, pki, batch):
    # Gateway side: trusting only the gateway CA, the engine's certificate fails
    ctx = client_context(str(pki / "gateway-ca.crt"), str(pki / f"gateways/{GATEWAY}.crt"), str(pki / f"gateways/{GATEWAY}.key"))
    with pytest.raises(httpx.ConnectError, match="CERTIFICATE_VERIFY_FAILED"):
        post(server, ctx, batch)

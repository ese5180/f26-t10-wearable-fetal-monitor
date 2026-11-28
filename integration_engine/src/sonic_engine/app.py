"""HTTP API (served over mutual TLS by `sonic-engine serve`, see tls.py).

  POST /v1/ingest     gateway batches (contract/README.md)
  POST /v1/wearables  a XIAO's certificate, forwarded by a gateway after the
                      XIAO's handshake (contract/README.md, "Signed readings")
  GET  /healthz     liveness

Who is calling is decided by the TLS client certificate, not by anything in
the request: the certificate's CN is the gateway's serial, and a gateway may
only send batches as itself (gateway.serial and the batch_id prefix must
match). Requests that arrive without a verified certificate are refused.

Patient assignment and other admin is done with the CLI (sonic-engine --help),
on the engine's host, against the same database.
"""

import base64
import binascii
import json
import logging
import re
from contextlib import asynccontextmanager

from fastapi import FastAPI, Request
from fastapi.concurrency import run_in_threadpool
from fastapi.responses import JSONResponse

from .config import Settings
from .forwarder import Forwarder, now_ms
from .hospital import Hospital, make_hospital
from .ingest import Ingestor, InvalidBatch
from .signing import InvalidCertificate, WearableVerifier
from .store import Store
from .tls import request_client_cn

log = logging.getLogger(__name__)


def create_app(
    settings: Settings | None = None,
    hospital: Hospital | None = None,
    run_forwarder: bool = True,
) -> FastAPI:
    settings = settings or Settings()
    store = Store(settings.db_path)
    ingestor = Ingestor(
        store,
        settings.contract_schema,
        WearableVerifier(settings.wearable_ca, settings.wearable_certs_dir, store.wearable_cert),
        settings.require_signatures,
        settings.hold_unverified_s * 1000,
    )
    if not settings.require_signatures:
        log.warning("wearable signatures not required (SONIC_REQUIRE_SIGNATURES=0): "
                    "unsigned fetal heart rate is accepted")
    forwarder = Forwarder(settings, store, hospital or make_hospital(settings, store))

    @asynccontextmanager
    async def lifespan(app: FastAPI):
        if run_forwarder:
            forwarder.start()
            log.info(
                "forwarding to %s, one reading per %d s",
                forwarder.hospital.name,
                settings.reading_interval_s,
            )
        yield
        if run_forwarder:
            forwarder.stop()

    app = FastAPI(title="Sonic Squad integration engine", lifespan=lifespan, docs_url=None, redoc_url=None, openapi_url=None)
    app.state.store = store
    app.state.forwarder = forwarder

    def error(status: int, message: str) -> JSONResponse:
        return JSONResponse({"error": message}, status_code=status)

    @app.post("/v1/ingest")
    async def ingest(request: Request):
        gateway = request_client_cn(request.scope)
        if not gateway:
            return error(401, "a gateway client certificate is required")
        body = bytearray()
        async for chunk in request.stream():
            body += chunk
            if len(body) > settings.max_body_bytes:
                return error(413, f"batch larger than {settings.max_body_bytes} bytes")
        try:
            batch = json.loads(body)
        except ValueError as e:
            return error(400, f"not JSON: {e}")

        # A gateway speaks only for itself. (Malformed batches fall through to
        # the schema check and get 422.)
        if isinstance(batch, dict):
            claimed = batch.get("gateway", {}).get("serial") if isinstance(batch.get("gateway"), dict) else None
            batch_id = batch.get("batch_id")
            if (claimed is not None and claimed != gateway) or (
                isinstance(batch_id, str) and not batch_id.startswith(f"{gateway}-")
            ):
                log.warning("gateway %s sent a batch as %s (%s)", gateway, claimed, batch_id)
                return error(403, f"certificate is for gateway {gateway}; batches must be its own")

        try:
            result = await run_in_threadpool(ingestor.ingest, batch, now_ms())
        except InvalidBatch as e:
            log.warning("invalid batch from %s: %s", gateway, e)
            return error(422, str(e))
        new = result.pop("new_batch")
        log.info(
            "batch %s: %d accepted, %d duplicates, %d unverified%s",
            result["batch_id"],
            result["accepted"],
            result["duplicates"],
            result["unverified"],
            "" if new else " (batch already received)",
        )
        return JSONResponse(result, status_code=202 if new else 200)

    @app.post("/v1/wearables")
    async def wearable(request: Request):
        gateway = request_client_cn(request.scope)
        if not gateway:
            return error(401, "a gateway client certificate is required")
        body = await request.body()
        if len(body) > 4096:
            return error(413, "too large")
        try:
            msg = json.loads(body)
            serial, cert = msg["serial"], msg["cert"]
            if not isinstance(serial, str) or not re.fullmatch(r"[A-Za-z0-9_-]{1,32}", serial):
                raise ValueError("bad serial")
            der = base64.b64decode(cert, validate=True)
        except (ValueError, KeyError, TypeError, binascii.Error) as e:
            return error(422, f"expected {{\"serial\", \"cert\" (base64 DER)}}: {e}")
        try:
            result = await run_in_threadpool(ingestor.register_wearable, serial, der, gateway, now_ms())
        except InvalidCertificate as e:
            log.warning("gateway %s forwarded an invalid certificate for %s: %s", gateway, serial, e)
            return error(422, str(e))
        return JSONResponse(result, status_code=200)

    @app.get("/healthz")
    async def healthz():
        return {"ok": True, "hospital": forwarder.hospital.name}

    return app

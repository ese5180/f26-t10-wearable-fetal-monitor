"""Mutual TLS for the gateway API.

uvicorn can require a client certificate signed by our gateway CA
(ssl_cert_reqs=CERT_REQUIRED), but it doesn't tell the application which
certificate a request came with. ClientCertH11Protocol adds that: the
verified certificate's CN (the gateway's serial) goes into each request's
ASGI scope as scope["extensions"]["tls"]["client_cn"], so the API can check
that a gateway only sends batches as itself.

It is passed to uvicorn with its documented `http=` option; it relies only on
H11Protocol's `app` attribute and asyncio's transport.get_extra_info().
"""

import ssl

from uvicorn.protocols.http.h11_impl import H11Protocol


def client_cn(transport) -> str | None:
    ssl_object = transport.get_extra_info("ssl_object")
    if ssl_object is None:
        return None
    # getpeercert() returns the certificate only once it has been verified
    cert = ssl_object.getpeercert() or {}
    for rdn in cert.get("subject", ()):
        for key, value in rdn:
            if key == "commonName":
                return value
    return None


class ClientCertH11Protocol(H11Protocol):
    def connection_made(self, transport) -> None:
        super().connection_made(transport)
        cn = client_cn(transport)
        app = self.app

        async def with_client_cert(scope, receive, send):
            scope.setdefault("extensions", {})["tls"] = {"client_cn": cn}
            await app(scope, receive, send)

        self.app = with_client_cert


def request_client_cn(scope) -> str | None:
    return scope.get("extensions", {}).get("tls", {}).get("client_cn")


def client_context(ca: str, cert: str | None = None, key: str | None = None) -> ssl.SSLContext:
    """TLS context for connecting out: verifies the server against `ca`,
    optionally presenting a client certificate."""
    ctx = ssl.create_default_context(cafile=ca)
    ctx.minimum_version = ssl.TLSVersion.TLSv1_2
    if cert:
        ctx.load_cert_chain(cert, key)
    return ctx

"""sonic-engine: run the engine and administer it.

  serve                       run the API (HTTPS, gateway client certs required) and the forwarder
  devices                     devices seen, their patient and delivery state
  assign SERIAL PATIENT_ID    the patient wearing a device (FHIR Patient id)
  unassign SERIAL             the device is no longer on a patient
  retry-failed                re-queue readings the hospital rejected
  resend TYPE                 send already-delivered readings of TYPE again
  openemr register            register the engine as an OpenEMR API client
  openemr patients            list OpenEMR patients and their FHIR ids
"""

import argparse
import json
import logging
import sys
from datetime import datetime

from .config import Settings
from .forwarder import now_ms
from .store import Store


def _fmt_ms(t_ms: int | None) -> str:
    return datetime.fromtimestamp(t_ms / 1000).strftime("%Y-%m-%d %H:%M:%S") if t_ms else "-"


def cmd_serve(args, s: Settings) -> None:
    import ssl

    import uvicorn

    from .app import create_app
    from .tls import ClientCertH11Protocol

    for name in ("tls_cert", "tls_key", "tls_client_ca"):
        path = getattr(s, name)
        if not path.exists():
            raise SystemExit(f"error: {path} missing (SONIC_{name.upper()}); run pki/make-certs.sh init")
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(name)s: %(message)s")
    uvicorn.run(
        create_app(s),
        host=args.host,
        port=args.port,
        log_level="info",
        http=ClientCertH11Protocol,
        ssl_certfile=str(s.tls_cert),
        ssl_keyfile=str(s.tls_key),
        ssl_ca_certs=str(s.tls_client_ca),
        ssl_cert_reqs=ssl.CERT_REQUIRED,
    )


def cmd_devices(args, s: Settings) -> None:
    store = Store(s.db_path)
    devices = store.devices()
    if not devices:
        print("No devices yet. Send a batch (gateway-sim) first.")
    for d in devices:
        print(f"{d['serial']}  fw {d['fw'] or '?'}  via gateway {d['gateway']}  last seen {_fmt_ms(d['last_seen'])}")
        print(f"  patient: {d['patient_id'] or '(none; readings are held)'}")
        for type_name, v in sorted(d["latest"].items()):
            sim = " (simulated)" if v.get("simulated") else ""
            print(f"  latest {type_name}: {v['v']:g}{sim} at {_fmt_ms(v['t'])}")
        print("  summaries: " + (", ".join(f"{n} {st}" for st, n in sorted(d["readings"].items())) or "none yet"))
        print("  live trace chunks: " + (", ".join(f"{n} {st}" for st, n in sorted(d["traces"].items())) or "none yet"))
    errors = store.last_errors()
    if errors:
        print("\nRecent delivery errors:")
        for e in errors:
            print(f"  {e['key']} ({e['state']}, {e['attempts']} attempts): {e['last_error']}")


def _assignments_from_hospital(s: Settings) -> None:
    if s.hospital == "openemr" and s.assignment_sync_s > 0:
        raise SystemExit(
            "error: wearables are linked in OpenEMR (the patient's Fetal Heart Rate card);"
            " the engine syncs them from there"
        )


def cmd_assign(args, s: Settings) -> None:
    _assignments_from_hospital(s)
    store = Store(s.db_path)
    since = int(datetime.fromisoformat(args.since).astimezone().timestamp() * 1000) if args.since else None
    start, released = store.assign(args.serial, args.patient_id, now_ms(), since)
    print(
        f"{args.serial} -> Patient/{args.patient_id} from {_fmt_ms(start) if start else 'the beginning'};"
        f" {released} held readings released"
    )


def cmd_unassign(args, s: Settings) -> None:
    _assignments_from_hospital(s)
    ok = Store(s.db_path).unassign(args.serial, now_ms())
    print(f"{args.serial} unassigned" if ok else f"{args.serial} had no patient")


def cmd_retry_failed(args, s: Settings) -> None:
    print(f"{Store(s.db_path).retry_failed()} readings re-queued")


def cmd_resend(args, s: Settings) -> None:
    from .registry import TYPES

    if args.type not in TYPES:
        raise SystemExit(f"error: unknown type {args.type!r}; one of {', '.join(TYPES)}")
    print(f"{Store(s.db_path).requeue_sent(args.type)} {args.type} readings queued to send again")


def cmd_openemr(args, s: Settings) -> None:
    from .hospital.openemr import OpenEMR, register_client

    if args.action == "register":
        reg = register_client(s)
        print(json.dumps({k: reg.get(k) for k in ("client_id", "client_name", "scope", "grant_types")}, indent=2))
        print(f"\nSigning key: {s.openemr_key.resolve()} (private; OpenEMR has only the public key)")
        print("\nAdd to integration_engine/.env:")
        print(f"SONIC_OPENEMR_CLIENT_ID={reg['client_id']}")
        print(
            "\nThen in OpenEMR, Admin > System > API Clients > Sonic Squad integration engine:"
            " Enable Client."
        )
    elif args.action == "patients":
        patients = OpenEMR(s, Store(s.db_path)).patients()
        if not patients:
            print("OpenEMR has no patients. Add one in OpenEMR (Patient > New/Search), then run this again.")
        for p in patients:
            print(f"{p['id']}  {p['name']}  born {p['birthDate']}")


def main(argv: list[str] | None = None) -> None:
    p = argparse.ArgumentParser(prog="sonic-engine", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)

    sp = sub.add_parser("serve", help="run the HTTP API and the forwarder")
    sp.add_argument("--host", default="127.0.0.1", help="0.0.0.0 to accept a real gateway on the LAN")
    sp.add_argument("--port", type=int, default=8443)
    sp.set_defaults(fn=cmd_serve)

    sub.add_parser("devices", help="devices, patients, delivery state").set_defaults(fn=cmd_devices)

    sp = sub.add_parser("assign", help="assign a device to a patient")
    sp.add_argument("serial", help="XIAO serial, as in the batches")
    sp.add_argument("patient_id", help="FHIR Patient id (see: openemr patients)")
    sp.add_argument("--since", help="local date/time the patient started wearing it, e.g. 2026-11-26T09:00")
    sp.set_defaults(fn=cmd_assign)

    sp = sub.add_parser("unassign", help="device no longer on a patient")
    sp.add_argument("serial")
    sp.set_defaults(fn=cmd_unassign)

    sub.add_parser("retry-failed", help="re-queue rejected readings").set_defaults(fn=cmd_retry_failed)

    sp = sub.add_parser("resend", help="send delivered readings of a type again")
    sp.add_argument("type", help="measurement type, e.g. fetal_heart_rate")
    sp.set_defaults(fn=cmd_resend)

    sp = sub.add_parser("openemr", help="OpenEMR setup helpers")
    sp.add_argument("action", choices=["register", "patients"])
    sp.set_defaults(fn=cmd_openemr)

    args = p.parse_args(argv)
    try:
        args.fn(args, Settings())
    except Exception as e:  # CLI: one line, not a traceback
        if args.cmd == "serve":
            raise
        sys.exit(f"error: {e}")


if __name__ == "__main__":
    main()

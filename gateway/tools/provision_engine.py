"""Provision the gateway's integration-engine credentials over its serial
console, into TF-M Protected Storage (see src/uplink/engine_creds.h).

Needs a debug build on the gateway (overlay-debug.conf: it has the shell).
Run on the computer the DK is plugged into, after making the certificate:

    pki/make-certs.sh gateway <serial>        # serial: "engine status" prints it
    uv run --with pyserial gateway/tools/provision_engine.py \
        --port /dev/ttyACM1 --serial <serial>

Sends pki/out/server-ca.crt and pki/out/gateways/<serial>.{crt,key} one PEM
line at a time ("engine cred line ..."), then shows "engine status".
The private key passes over the USB serial link once. The script turns the
shell's echo off while sending, and the gateway has no command to read a
credential back; the shell's command history still holds the last lines in
RAM, so reset the board afterwards.
"""

import argparse
import re
import sys
import time
from pathlib import Path

import serial

ROOT = Path(__file__).resolve().parents[2]
PKI = ROOT / "pki" / "out"


def command(port: serial.Serial, line: str, expect: str, timeout: float = 5.0) -> str:
    port.reset_input_buffer()
    port.write(line.encode() + b"\r\n")
    end = time.monotonic() + timeout
    out = b""
    while time.monotonic() < end:
        out += port.read(port.in_waiting or 1)
        text = out.decode(errors="replace")
        if expect in text:
            return text
        if "rror" in text and "\n" in text.split(line[:20], 1)[-1]:
            break
    raise RuntimeError(f"no {expect!r} after {line.split()[0:3]}: {out.decode(errors='replace')[-300:]}")


def send(port: serial.Serial, name: str, path: Path) -> None:
    pem = path.read_text().strip().splitlines()
    if not pem or not pem[0].startswith("-----BEGIN"):
        raise SystemExit(f"{path} is not PEM")
    command(port, f"engine cred begin {name}", "Send")
    for line in pem:
        command(port, f"engine cred line {line}", "ok ")
    command(port, "engine cred end", f"stored {name}", timeout=15)
    print(f"stored {name} ({path.name})")


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--port", required=True, help="the DK's console, e.g. /dev/ttyACM1")
    p.add_argument("--serial", required=True, help="gateway serial = certificate CN")
    p.add_argument("--baud", type=int, default=115200)
    a = p.parse_args()

    files = {
        "ca": PKI / "server-ca.crt",
        "cert": PKI / "gateways" / f"{a.serial}.crt",
        "key": PKI / "gateways" / f"{a.serial}.key",
    }
    for path in files.values():
        if not path.exists():
            sys.exit(f"{path} missing: run pki/make-certs.sh gateway {a.serial}")

    with serial.Serial(a.port, a.baud, timeout=0.2) as port:
        port.write(b"\r\n")
        time.sleep(0.5)
        # Wait for the whole status (its last line), then read the serial line
        status = command(port, "engine status", "last result")
        match = re.search(r"Gateway serial \(certificate CN\): *(\S*)", status)
        actual = match.group(1) if match else ""
        if actual != a.serial:
            sys.exit(
                f"The gateway's serial is {actual or '(none)'!r}, not {a.serial!r}.\n"
                f"Make its certificate with: pki/make-certs.sh gateway {actual or '<serial>'}\n\n{status}"
            )
        port.write(b"shell echo off\r\n")
        time.sleep(0.3)
        try:
            for name, path in files.items():
                send(port, name, path)
        finally:
            port.write(b"shell echo on\r\n")
            time.sleep(0.3)
        print(command(port, "engine status", "last result").strip())
        print("\nDone. Reset the board (clears the shell history) and flash the build you want.")


if __name__ == "__main__":
    main()

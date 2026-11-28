"""Provision a board's credentials over its serial console.

Gateway (default): the integration-engine credentials and the wearable CA,
into TF-M Protected Storage (src/uplink/engine_creds.h). XIAO (--device
xiao): its secure-pairing credentials, into NCS trusted storage
(peripheral_hr/src/wearable_creds.h). Both need a debug build
(overlay-debug.conf: it has the shell); the XIAO also needs
overlay-secure-pairing.conf. Run on the computer the board is plugged into,
after making the certificate:

    pki/make-certs.sh gateway <serial>        # serial: "engine status" prints it
    uv run --with pyserial gateway/tools/provision_engine.py \
        --port /dev/ttyACM2 --serial <serial>

    pki/make-certs.sh wearable <serial>       # serial: "auth status" prints it
    uv run --with pyserial gateway/tools/provision_engine.py \
        --device xiao --port /dev/ttyACM0 --serial <serial>

Gateway: pki/out/server-ca.crt, gateways/<serial>.{crt,key} and
wearable-ca.crt (for secure pairing; skipped if missing). XIAO:
pki/out/gateway-ca.crt and wearables/<serial>.{crt,key}. Each is sent one
PEM line at a time ("... cred line ..."), then the status is shown.
The private key passes over the USB serial link once. The script turns the
shell's echo off while sending, and neither board has a command to read a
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
    # Paced: the shell's receive buffer is 64 bytes, and over USB (the XIAO)
    # a whole line arrives at once and overflows it
    data = line.encode() + b"\r\n"
    for i in range(0, len(data), 16):
        port.write(data[i : i + 16])
        port.flush()
        time.sleep(0.01)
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


# Per board: shell command, status line naming the serial, status's last line
DEVICES = {
    "gateway": ("engine", r"Gateway serial \(certificate CN\): *(\S*)", "last result"),
    "xiao": ("auth", r"Wearable serial \(certificate CN\): *(\S*)", "handshake"),
}


def send(port: serial.Serial, cmd: str, name: str, path: Path) -> None:
    pem = path.read_text().strip().splitlines()
    if not pem or not pem[0].startswith("-----BEGIN"):
        raise SystemExit(f"{path} is not PEM")
    command(port, f"{cmd} cred begin {name}", "Send")
    for line in pem:
        command(port, f"{cmd} cred line {line}", "ok ")
    command(port, f"{cmd} cred end", f"stored {name}", timeout=15)
    print(f"stored {name} ({path.name})")


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--device", choices=DEVICES, default="gateway")
    p.add_argument("--port", required=True, help="the board's shell console, e.g. /dev/ttyACM2")
    p.add_argument("--serial", required=True, help="the board's serial = certificate CN")
    p.add_argument("--baud", type=int, default=115200)
    a = p.parse_args()
    cmd, serial_re, last = DEVICES[a.device]

    if a.device == "gateway":
        kind = "gateway"
        files = {
            "ca": PKI / "server-ca.crt",
            "cert": PKI / "gateways" / f"{a.serial}.crt",
            "key": PKI / "gateways" / f"{a.serial}.key",
        }
        if (PKI / "wearable-ca.crt").exists():
            files["wca"] = PKI / "wearable-ca.crt"
        else:
            print("No pki/out/wearable-ca.crt: skipping wca (secure pairing won't work)")
    else:
        kind = "wearable"
        files = {
            "gca": PKI / "gateway-ca.crt",
            "cert": PKI / "wearables" / f"{a.serial}.crt",
            "key": PKI / "wearables" / f"{a.serial}.key",
        }
    for path in files.values():
        if not path.exists():
            sys.exit(f"{path} missing: run pki/make-certs.sh {kind} {a.serial}")

    with serial.Serial(a.port, a.baud, timeout=0.2) as port:
        port.write(b"\r\n")
        time.sleep(0.5)
        # Wait for the whole status (its last line), then read the serial line
        status = command(port, f"{cmd} status", last)
        match = re.search(serial_re, status)
        actual = match.group(1) if match else ""
        if actual != a.serial:
            sys.exit(
                f"The {a.device}'s serial is {actual or '(none)'!r}, not {a.serial!r}.\n"
                f"Make its certificate with: pki/make-certs.sh {kind} {actual or '<serial>'}\n\n{status}"
            )
        port.write(b"shell echo off\r\n")
        time.sleep(0.3)
        try:
            for name, path in files.items():
                send(port, cmd, name, path)
        finally:
            port.write(b"shell echo on\r\n")
            time.sleep(0.3)
        print(command(port, f"{cmd} status", last).strip())
        print("\nDone. Reset the board (clears the shell history) and flash the build you want.")


if __name__ == "__main__":
    main()

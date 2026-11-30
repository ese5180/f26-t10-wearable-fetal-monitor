"""Compile the gateway's batch writer for the host and check its output
against the contract schema, with the engine's own validator.

    cd integration_engine && uv run python ../gateway/tests/vitals_json/run.py
"""

import base64
import json
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT / "integration_engine" / "src"))

from sonic_engine.ingest import Ingestor, InvalidBatch  # noqa: E402
from sonic_engine.store import Store  # noqa: E402


def main() -> int:
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "vj"
        cmd = ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", f"-I{ROOT / 'common/fhr_wire'}",
               str(HERE / "main.c"), str(ROOT / "gateway/src/uplink/vitals_json.c"), "-o", str(exe)]
        # With address/UB sanitizers where the host has them
        if subprocess.run([*cmd, "-fsanitize=address,undefined"], capture_output=True).returncode:
            print("(sanitizers not available, plain build)")
            subprocess.run(cmd, check=True)
        run = subprocess.run([str(exe)], capture_output=True, text=True, check=True)
        ingestor = Ingestor(Store(Path(tmp) / "t.db"), ROOT / "contract/ingest-batch.schema.json")

    names = run.stderr.split()
    lines = run.stdout.splitlines()
    failed = 0

    def check(name, ok, detail=""):
        nonlocal failed
        print(f"{'ok  ' if ok else 'FAIL'} {name} {detail}")
        failed += not ok

    for name, line in zip(names, lines):
        if name in ("one_device", "two_devices", "worst_case_sized_to_fit"):
            try:
                batch = json.loads(line)
                result = ingestor.ingest(batch, 0)
                check(name, True, f"({len(line)} bytes, {result['accepted']} values)")
            except (ValueError, InvalidBatch) as e:
                check(name, False, f"{e}\n{line}")
        elif name == "wearable_cert":
            body = json.loads(line)
            check(name, body["serial"] == "7BA7BD6C04540382"
                  and base64.b64decode(body["cert"]) == bytes(i & 0xFF for i in range(500)), f"({len(line)} bytes)")
        elif name == "wearable_cert_overflow":
            check(name, line == "OVERFLOW")
        elif name == "overflow_detected":
            check(name, line == "OVERFLOW")
        elif name == "safe_tokens":
            check(name, line == "11000", line)

    one = json.loads(lines[0])
    first = one["devices"][0]["observations"][0]
    check("zero_sent_as_zero", first["v"] == [140, 141, 0, 143, 255])
    check("seq_and_xiao_time", first["seq"] == 0 and first["t0"] == 1795705800000 and first["dt_ms"] == 1000)
    sig = base64.b64decode(first["sig"])
    check("signature_base64", sig == bytes((i * 37 + 1) & 0xFF for i in range(71)), first["sig"])
    check("signature_72_bytes", len(base64.b64decode(one["devices"][0]["observations"][1]["sig"])) == 72)
    check("simulated_flag", first["simulated"] is False
          and one["devices"][0]["observations"][1]["simulated"] is True)
    two = json.loads(lines[1])
    check("unsigned_has_no_sig", "sig" not in two["devices"][1]["observations"][0])
    check("seq_full_range", two["devices"][1]["observations"][0]["seq"] == 4294967290)
    check("batch_id_format", one["batch_id"] == "F4CE36A0B1C2-3-1")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())

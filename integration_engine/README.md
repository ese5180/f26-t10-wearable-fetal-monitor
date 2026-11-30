# Integration engine

Receives the gateway's measurement batches and delivers them to the hospital
EHR (the demo OpenEMR in `../emr-demo/`) as FHIR R4 Observations.

```
gateway ══mutual TLS══▶ engine ════════ TLS (verified) ═══════════▶ OpenEMR
(or gateway-sim)        1. who: client certificate CN = gateway    POST /oauth2/default/token
  client cert from      2. validate (contract/ JSON Schema)          (client_credentials + signed JWT)
  the gateway CA        3. store samples (SQLite, deduped)         POST /fhir/Encounter (once per patient per day)
                        4. device → patient (assign)               POST /fhir/Observation (one per reading)
                        5. live trace: every value, as it arrives
                        6. summary: one reading per minute (median)
                        7. forwarder: send, retry, backoff
```

The gateway → engine format is in [`../contract/README.md`](../contract/README.md).

## Security

Both links are authenticated in both directions and encrypted. There are no
passwords or shared secrets anywhere; every identity is a private key that
never leaves its owner.

**Gateway → engine: HTTPS with mutual TLS.**
- The engine's certificate is signed by the **server CA**; a gateway trusts
  only that CA, so it can't be talked into sending patient data elsewhere.
- Each gateway has its own certificate from the **gateway CA**, with its serial
  as the CN. The engine refuses the TLS handshake without one, and refuses
  plain HTTP.
- A gateway can only send batches as itself: `gateway.serial` and the
  `batch_id` prefix must equal its certificate's CN (else 403). Resent or
  replayed batches change nothing (`batch_id` dedupe).
- The two CAs are separate, so a server certificate can't be used as a gateway
  certificate (and vice versa).
- uvicorn verifies client certificates itself, but doesn't tell the app which
  one was used; `src/sonic_engine/tls.py` adds that (the CN) to each request.

**Wearable → engine: signed readings (SEC 04).**
- Each XIAO signs its fetal heart rate batches with its own key; its
  certificate comes from the **wearable CA** (CN = its serial). The engine
  checks every signature itself (`src/sonic_engine/signing.py`), so it
  doesn't have to trust the gateway with the readings; unsigned or altered
  ones are dropped and counted as `unverified` (contract "Signed readings").
- The engine only needs the **wearable CA** (`SONIC_WEARABLE_CA`). Each
  XIAO's certificate comes from the gateway, which received it in the
  XIAO's pairing handshake and forwards it (`POST /v1/wearables`); the
  engine checks it against the CA and keeps it in its database. Readings
  that arrive before it are held for up to an hour, then checked. So a new
  XIAO needs no engine setup. `SONIC_WEARABLE_CERTS_DIR` (default
  `../pki/out/wearables`) can pre-load certificates; on another host just
  copy `wearable-ca.crt`.
- For development only, `SONIC_REQUIRE_SIGNATURES=0` accepts unsigned readings.

**Engine → OpenEMR: verified TLS + SMART Backend Services.**
- OpenEMR's HTTPS certificate is signed by our server CA (mounted into the
  container by `emr-demo/docker-compose.yml`), and the engine always verifies
  it, hostname included. There is no switch to turn verification off.
- Login is the client-credentials grant with `private_key_jwt`: the engine
  has an RSA key (`openemr-client.key`, mode 600, made at registration);
  OpenEMR was given only the public key. For every access token the engine
  signs a fresh JWT (RS384, 5 min expiry, unique `jti`, audience = OpenEMR's
  token URL). Tokens last 60 s.
- Scopes are only what the engine does: `system/Encounter.write`,
  `system/Observation.write`, `system/DeviceAssociation.read` (which
  wearable is on which patient, from our module), and `system/Patient.read`
  (used only by `sonic-engine openemr patients`). No read of other records,
  no bulk export.
  OpenEMR runs these requests as its built-in `oe-system` user.

**Keys and certificates** come from `../pki/make-certs.sh` (ECDSA P-256),
in `../pki/out/` (git-ignored). Whoever has `gateway-ca.key` can create
gateways, so in a real deployment the CA keys live offline, not next to the
engine.

**Not covered (yet):** revoking a single gateway's certificate (today: re-make
the gateway CA and re-issue the rest); encryption of `engine.db` at rest; the
admin CLI is trusted because it runs on the engine's host. A gateway is
trusted to report its own XIAOs truthfully.

## How the hospital side works

**Patients are OpenEMR's job, not the firmware's.** Batches name XIAOs by
serial. A nurse links a wearable to the patient on the patient's **Fetal Heart
Rate** card in OpenEMR (typing the serial from its label); OpenEMR stores the
association with its start and end. The engine syncs them every 15 s
(`SONIC_ASSIGNMENT_SYNC_S`) from `GET /fhir/DeviceAssociation` (our OpenEMR
module) and matches each value to whoever wore the wearable at that time.
Data from a wearable with no patient is *held*, and sent once it's linked. If
OpenEMR can't be reached, the last synced copy stays in use.
(`sonic-engine assign` is for running without OpenEMR, `SONIC_HOSPITAL=log`.)

**Two outputs from the same data.** The gateway sends every fetal heart rate
value (one a second) in a batch every 10 s. The engine sends OpenEMR:

| | What | When | Where in OpenEMR |
|---|---|---|---|
| **Live trace** | every value, unaveraged: FHIR Observation with `valueSampledData` (up to `SONIC_TRACE_MAX_POINTS` values each) | as each batch arrives, ~10-15 s behind real time | the module's trace table, shown on the patient dashboard's **Fetal Heart Rate** card and its full-trace page |
| **Summary** | one reading per minute (`SONIC_READING_INTERVAL_S`): the median, timed at the start of the minute | 30 s after the minute ends (`SONIC_WINDOW_GRACE_S`), so late values still count | the encounter's Observation form, one row per minute |

The trace path has no grace period; `SONIC_TRACE=false` turns it off. The
resolution is whatever the gateway sends (`CONFIG_GATEWAY_VITALS_DT_MS`): the
engine follows the batch's `dt_ms`.

**Where fetal heart rate lands.** OpenEMR's own FHIR API can only write
Observations into its vitals form, which has no fetal heart rate field. Our
OpenEMR module (`../emr-demo/oe-module-sonic/`) takes over
`POST /fhir/Observation` for LOINC **55283-6** and stores the reading in
OpenEMR's **Observation** encounter form, labelled **Fetal Heart rate**, one
table per encounter. Never as the patient's pulse: without the module,
OpenEMR rejects these readings and the engine marks them failed.

What each reading needs, and what the engine does:

| Requirement | What the engine does |
|---|---|
| Category `vital-signs`, LOINC code | Fetal heart rate: LOINC 55283-6 only |
| `subject`: a Patient | The assigned patient |
| `encounter`: readings are filed under one | Opens one encounter per patient per day ("Continuous fetal monitoring", class `AMB`) and reuses it |
| `effectiveDateTime` | Start of the reading's minute, with the engine host's time zone offset (OpenEMR converts to its own time zone setting) |
| No second reading of the same code at the same time | The module answers a repeat with the stored reading (200), so a resend never duplicates |

Ambient temperature (and anything else marked `device` in
`src/sonic_engine/registry.py`) stays in the engine: it's about the room, not
the patient. `sonic-engine devices` shows it.

**Failures.** Network errors, OpenEMR down, or a login problem: the reading is
retried after 30 s, doubling to 10 min, and nothing is lost. OpenEMR rejecting
the reading itself (HTTP 400): it's marked *failed* with OpenEMR's message
(`sonic-engine devices` shows it), and `sonic-engine retry-failed` re-queues
it after the cause is fixed.

**Why FHIR and not HL7 v2:** most hospital interface engines take device
data as HL7 v2 ORU^R01 messages (the IHE PCD-01 profile) over MLLP. OpenEMR
doesn't take vitals that way, and FHIR is where EHR APIs are heading
(and what US regulation requires them to offer). An HL7 v2 connector would be
another file in `src/sonic_engine/hospital/` with the same `send()`.

## Running it

Needs [uv](https://docs.astral.sh/uv/) and openssl. From this directory:

```bash
uv sync                               # create .venv with the dependencies
cp .env.example .env                  # then edit .env
../pki/make-certs.sh init             # CAs, engine and OpenEMR certificates
../pki/make-certs.sh gateway SIMGW0001   # certificate for the simulated gateway
uv run pytest                         # tests (no OpenEMR needed)
```

### Without OpenEMR (prints the FHIR it would send)

```bash
uv run sonic-engine serve                          # terminal 1 (SONIC_HOSPITAL=log), https://localhost:8443
uv run gateway-sim --backfill 10 --count 10        # terminal 2: 10 minutes of data at once
uv run sonic-engine assign 5100000000000001 demo-patient
uv run sonic-engine devices
```

### With OpenEMR

1. Give OpenEMR our certificate: with the certificates made (above), recreate
   the container so it picks up the mounts in `emr-demo/docker-compose.yml`:
   ```bash
   cd ../emr-demo && docker compose up -d && cd -
   curl --cacert ../pki/out/server-ca.crt -sI https://localhost:9300/ | head -1   # verifies OK
   ```
2. Enable our module (stores fetal heart rate under its own code; see
   `../emr-demo/oe-module-sonic/README.md`): **Admin → Modules → Manage
   Modules → Unregistered → Register**, then **Install** and **Enable**.
   In OpenEMR (https://localhost:9300, admin/pass), **Admin → Config →
   Connectors**: **Enable OpenEMR Standard FHIR REST API**, **Enable OpenEMR
   FHIR System Scopes**, **Site Address** `https://localhost:9300`. The
   password grant isn't used and can stay **Off**. Save.
3. Register the engine (creates `openemr-client.key`, sends OpenEMR only the
   public key), and put the `SONIC_OPENEMR_CLIENT_ID=` line it prints in `.env`:
   ```bash
   uv run sonic-engine openemr register
   ```
   Then **Admin → System → API Clients** → "Sonic Squad integration engine":
   check that its scopes are exactly `api:fhir system/Patient.read
   system/Encounter.write system/Observation.write
   system/DeviceAssociation.read`, then **Enable Client**.
   With system scopes on, enabling a client is what grants it access to every
   patient, so only enable clients you registered yourself, after checking
   their scopes. The client registered earlier for the password grant can be
   deleted there.
4. In `.env`, set `SONIC_HOSPITAL=openemr`.
5. Run it:
   ```bash
   uv run sonic-engine serve --host 0.0.0.0                # terminal 1
   uv run sonic-engine devices                             # delivery state, errors
   ```
   In OpenEMR, open the patient and link the wearable's serial on the **Fetal
   Heart Rate** card. With the simulator (`uv run gateway-sim`), its XIAOs are
   `5100000000000001`, `5100000000000002`, ...; give each a key first
   (`pki/make-certs.sh wearable 5100000000000001`), since the engine only
   keeps signed readings.
6. In OpenEMR, open the patient: the dashboard's **Fetal Heart Rate** card
   shows the latest value and the last 10 minutes (refreshes every 5 s), and
   **Full trace** opens the whole trace; the encounter "Continuous fetal
   monitoring" has an **Observation Form** with a summary row per minute:
   `LOINC:55283-6 · Fetal Heart rate · <value> · /min`.

### Real gateway

The engine listens on localhost by default. For a gateway on the network,
re-issue the engine's certificate with the name or address the gateway will
use, make the gateway's certificate, and listen on all interfaces:

```bash
ENGINE_SANS="IP:192.168.1.20" ../pki/make-certs.sh engine
../pki/make-certs.sh gateway <gateway serial>     # goes into the gateway's firmware/storage
uv run sonic-engine serve --host 0.0.0.0
```

The gateway needs `server-ca.crt` (to verify the engine) and its own
certificate and key, which it keeps in TF-M Protected Storage: see
"Fetal heart rate to the integration engine" in `../gateway/README.md` for
provisioning (`gateway/tools/provision_engine.py`). The gateway's serial (its
Wi-Fi MAC) is the certificate's CN.

### gateway-sim

Behaves like the gateway: one batch per `--period` (60 s), each XIAO's fetal
heart rate every `--dt` (5 s) with occasional 0s (no heart rate detected), an ambient temperature,
batch ids `<gateway>-<boot>-<seq>`, in-order resends with backoff while the
engine is down, over mutual TLS with `pki/out/gateways/<serial>.crt`.
`uv run gateway-sim --help` for options: `--devices`, `--backfill`, `--count`,
`--duplicate` (send every batch twice), `--invalid` (expect 422),
`--simulated` (flag the heart rate as simulated, as a XIAO set to `fhr source sim`),
`--gateway-serial` (needs its certificate).

### Settings

All in `.env` or environment variables; see `.env.example` and
`src/sonic_engine/config.py`. The database is `engine.db` (`SONIC_DB_PATH`);
delete it to start over.

## Layout

| File | |
|---|---|
| `src/sonic_engine/app.py` | HTTP API: `POST /v1/ingest`, `GET /healthz` |
| `src/sonic_engine/tls.py` | Mutual TLS: client certificate CN into each request; TLS contexts |
| `src/sonic_engine/ingest.py` | Validate a batch against the contract schema, flatten to samples |
| `src/sonic_engine/registry.py` | Measurement types (units, ranges, LOINC, patient or device) |
| `src/sonic_engine/store.py` | SQLite: samples, traces and readings with their delivery state, assignments, encounters |
| `src/sonic_engine/forwarder.py` | Background thread: samples → traces and readings → hospital, retries |
| `src/sonic_engine/fhir.py` | The FHIR Observations (summary and SampledData trace) and Encounter the engine sends |
| `src/sonic_engine/hospital/openemr.py` | OpenEMR connector (Backend Services login, encounters, Observations) |
| `../emr-demo/oe-module-sonic/` | OpenEMR module: stores fetal heart rate in the Observation form |
| `src/sonic_engine/hospital/log.py` | Connector that only logs |
| `src/sonic_engine/cli.py` | `sonic-engine` commands |
| `src/sonic_engine/gateway_sim.py` | `gateway-sim` |

OpenEMR's FHIR `Device` is for implanted devices, so the wearable is only
named in each Observation (`device.identifier`), not registered.

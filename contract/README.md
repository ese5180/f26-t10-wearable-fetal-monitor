# Gateway → integration engine data contract

How the gateway hands clinical measurements to the integration engine, and
how the engine turns them into FHIR. The firmware (`gateway/`) and the
engine (`integration_engine/`) both follow this document.

- Schema: [`ingest-batch.schema.json`](ingest-batch.schema.json) (JSON Schema 2020-12)
- Example: [`examples/batch.json`](examples/batch.json)

**Contract version: 1** (the `schema` field in every batch).

## Design rules

1. **The gateway knows devices, never patients.** A batch names XIAOs by
   their Memfault serial. Which patient wears which XIAO is held only in the
   engine, so no patient data is stored on or sent by firmware.
2. **New data = a new `type`, not a new format.** Every measurement is an
   entry in `observations` with a `type` from the [type registry](#type-registry).
   Adding a measurement means adding a row to the registry; the batch format,
   the gateway's upload code and the engine's ingest code don't change.
3. **The contract doesn't depend on Bluetooth.** Whatever GATT service a
   value arrived over, it is sent the same way.
4. **Safe to resend.** The gateway may send the same batch twice (lost
   response, reboot). The engine must not create duplicate data
   ([Idempotency](#idempotency)).

## Transport

| | |
|---|---|
| Method / path | `POST /v1/ingest` |
| Body | `application/json`, one batch, at most 16 KB |
| Security | HTTPS (TLS 1.2+) with mutual TLS, always. The gateway verifies the engine's certificate against the server CA, and presents its own certificate from the gateway CA whose CN is its serial. A gateway may only send batches as itself: `gateway.serial` and the `batch_id` prefix must equal its certificate's CN. No tokens or passwords (`pki/make-certs.sh`, `integration_engine/README.md` "Security") |
| Sender | The gateway's uplink thread, every 10 s while any XIAO has data (Kconfig) |

The gateway sends one request at a time and waits for the response before
sending the next batch.

### Responses

| Status | Meaning | Gateway does |
|---|---|---|
| `200` / `202` | Accepted (including "already had this batch") | Drop the batch |
| `400` / `422` | Batch is invalid and never will be valid | Drop it, log an error (don't retry forever) |
| `401` / `403` | No client certificate / batch not this gateway's own (a configuration error: serial and certificate disagree) | Keep it, retry with backoff, log an error |
| `413` | Too large | Split (send fewer devices/samples per batch) |
| `429`, `5xx`, no response | Temporary | Keep it, retry with backoff (30 s up to 10 min, as the Memfault relay does) |

Response body (informational; the gateway only needs the status code):

```json
{ "batch_id": "F4CE36A0B1C2-3-128", "accepted": 24, "duplicates": 0, "dropped": 1, "unverified": 0, "unknown_types": [] }
```

## Batch format

```json
{
  "schema": 1,
  "batch_id": "F4CE36A0B1C2-3-128",
  "gateway": { "serial": "F4CE36A0B1C2", "fw": "0.2.0" },
  "sent_at": 1795705860000,
  "devices": [
    {
      "serial": "ZXB0F3A91C4D77E2",
      "fw": "0.3.1",
      "observations": [
        { "type": "fetal_heart_rate", "t0": 1795705800000, "dt_ms": 5000,
          "v": [92, 93, 95, 96, null, 98, 99, 101, 100, 99, 97, 96] },
        { "type": "ambient_temperature", "t": 1795705830000, "v": 22.4 }
      ]
    }
  ]
}
```

### Top level

| Field | Type | Req | Meaning |
|---|---|---|---|
| `schema` | int | yes | Contract major version. Currently `1` |
| `batch_id` | string | yes | Unique per batch from this gateway: `<gateway serial>-<boot count>-<sequence>`. Reused unchanged when the same batch is resent |
| `gateway.serial` | string | yes | Gateway's serial (its Wi-Fi MAC, as in Memfault) |
| `gateway.fw` | string | yes | Gateway firmware version (`gateway/VERSION`) |
| `sent_at` | int | yes | When the batch was built, Unix time in **milliseconds** (UTC). `0` if the gateway has no time yet |
| `devices` | array | yes | 1 or more devices (XIAOs) |

### Device

| Field | Type | Req | Meaning |
|---|---|---|---|
| `serial` | string | yes | XIAO's Memfault serial (the gateway reads it over MDS). The engine's key for the device |
| `fw` | string | no | XIAO firmware version, if the gateway knows it |
| `observations` | array | yes | 1 or more observations |

### Observation

One of two shapes:

**Single value:** `{ "type", "t", "v" }`

**Series** of evenly spaced values: `{ "type", "t0", "dt_ms", "v": [ ... ] }`,
plus `seq` and `sig` when the wearable signed it ([Signed readings](#signed-readings)).
Value *i* was measured at `t0 + i × dt_ms`. `null` means no value for that
slot (sensor lost contact, value out of range); the engine skips it.

| Field | Type | Meaning |
|---|---|---|
| `type` | string | Key into the [type registry](#type-registry) (lowercase, `a-z0-9_`) |
| `t`, `t0` | int | Unix time in milliseconds (UTC): when the value was measured ([Timestamps](#timestamps)) |
| `dt_ms` | int | Spacing of a series, 100 ms to 1 h |
| `v` | number, or array of number/null | Value(s), in the **unit from the registry** (units are not repeated in the batch) |
| `q` | int 0–100, or array | Optional signal quality, same shape as `v` (planned for ultrasound data) |
| `seq` | int 0–2³²−1 | Series only: the wearable's number for the first value (it counts readings from its boot) |
| `sig` | string | Series only: base64 signature by the wearable ([Signed readings](#signed-readings)); needs `seq` |
| `simulated` | bool | Series only: the readings come from the wearable's built-in simulator, not a sensor. Signed with the readings; the XIAO's fetal heart rate always has it |

The gateway passes the XIAO's batches on unchanged: each fetal heart rate
series is one XIAO batch of 5 readings, 1 s apart, with its `seq`, `sig` and
`simulated` (a XIAO set to `fhr source sim`; a batch is all one or the other).
A fetal heart rate of `0` means the XIAO detected no heart rate (Doppler not
connected, or nothing on its display); it is a value, not `null` (see
[FHIR mapping](#fhir-mapping-engine--hospital)). Older gateways sent it as
`null`; the engine accepts both.
A device usually has two of them per POST.

### Forward compatibility

- The engine **ignores fields it doesn't know** and **stores observations of
  types it doesn't know** without sending them to the hospital (and lists them
  in `unknown_types`). Firmware can therefore start sending a new type before
  the engine maps it.
- Adding fields or types is a minor change: `schema` stays `1`.
- Renaming/removing a field, or changing a type's unit or meaning, is a
  breaking change: bump `schema`. The engine keeps accepting the old version
  until all gateways are updated.

## Type registry

The single list of measurement types. To add one: add a row here, then
add it to the engine's mapping. The gateway's upload code doesn't change.

| `type` | Unit (UCUM) | Valid range | Source today | FHIR mapping |
|---|---|---|---|---|
| `fetal_heart_rate` | `/min` | 0–255 (all the XIAO can send; low values are never dropped) | XIAO's fetal heart rate service (`common/fhr_wire`), **signed**; from the Doppler, or simulated (`peripheral_hr/overlay-fhr-sim.conf`, `fhr source`) | `Observation`, category `vital-signs`, LOINC **55283-6** "Fetal Heart rate" (in OpenEMR: Observation form, via `emr-demo/oe-module-sonic`) |
| `heart_rate` | `/min` | 20–300 | None (reserved for maternal heart rate) | `Observation`, category `vital-signs`, LOINC **8867-4** "Heart rate" |
| `ambient_temperature` | `Cel` | −20–60 | Planned: XIAO's BME280 over the Environmental Sensing Service | `Observation` on the `Device` (not the patient), category `device`; it's room temperature, not a patient vital |
| `body_temperature` | `Cel` | 30–45 | None (reserved, in case a skin/body sensor is added) | `Observation`, category `vital-signs`, LOINC **8310-5** "Body temperature" |
| `battery_level` | `%` | 0–100 | Planned: BLE Battery Service | `Device` status only; not sent to the hospital |

Values outside the valid range are treated as `null`.

## FHIR mapping (engine → hospital)

FHIR R4. How the demo hospital (OpenEMR) is written to is in
[`integration_engine/README.md`](../integration_engine/README.md); this is the
mapping itself.

**Two kinds of Observation.** For each XIAO and patient type the engine sends:

- **the live trace:** each series as it arrives, unaveraged, as
  `valueSampledData` (`origin` 0 in the type's unit, `period` = `dt_ms`,
  `dimensions` 1, `data` the values separated by spaces with `E` for a slot
  without one), `effectiveDateTime` = the first value's time. A fetal heart
  rate `0` (none detected) is shown as `0`;
- **the summary:** one `Observation` per window (default 60 s) with
  `valueQuantity`, the median of the window's values, at the window's start.
  Fetal heart rate `0`s are left out of the median, and a window of only `0`s
  has no summary.
  EHRs store each reading as a chart row, and one every second would bury the
  clinician.

**Simulated readings** (`simulated: true`) are stored and sent, never mixed
with measured ones: a trace piece is all one or the other, and a window with
both has two summaries (identifier `.../<window start>/simulated` for the
simulated one). Each simulated `Observation` has `meta.security`
`http://terminology.hl7.org/CodeSystem/v3-ActReason` | `HTEST` ("test health
data") and a `note` saying it was simulated, not measured. OpenEMR
(`oe-module-sonic`) shows them as "Fetal Heart rate (simulated)" in the
Observation form and as a dashed orange line with a SIMULATED badge on the
chart.

The rest of this section describes both.

Each `Observation` has:
- `identifier`: `urn:sonic-squad:observation` | `<xiao serial>/<type>/<window start>`,
- `status: final`, `category: vital-signs`, `code` from the type registry
  (fetal heart rate: LOINC 55283-6 only, never also coded as heart rate),
- `subject`: the assigned `Patient`, never created by the engine: an operator
  assigns a XIAO serial to an existing patient's FHIR id in the engine,
- `encounter`, when the EHR needs one (OpenEMR does: one monitoring encounter
  per patient per day),
- `effectiveDateTime`: the window's start (summary) or the first value's time
  (trace),
- `valueQuantity` (summary) or `valueSampledData` (trace) with the
  registry's UCUM unit,
- `device`: the XIAO's serial as an identifier (`urn:sonic-squad:device-serial`).
  No `Device` resource is created.

`device` types (ambient temperature, battery) stay in the engine.

**No patient assigned:** the engine keeps the data but doesn't send it, then
sends it once an assignment covering that time is made.

## Idempotency

Three layers, so resends never duplicate data:

1. **Batch:** the engine records each `batch_id` it has accepted. A repeated
   `batch_id` returns `200` with `duplicates` set to the number of values it
   skipped, and changes nothing.
2. **Value:** the engine stores each value once, keyed
   `<xiao serial>/<type>/<t>`, so a value resent in a *different* batch
   (gateway reboot) is stored once. A late value whose window was already sent
   doesn't change or resend it.
3. **Hospital:** each window is sent once and its delivery recorded. If the
   engine dies between sending and recording, the hospital side recognises
   the resend (same code, encounter and time: OpenEMR's module answers with
   the stored reading) and it is counted as delivered.

## Timestamps

Every reading's time is the **XIAO's** clock when it was measured. The XIAO
sets its clock from the gateway (Current Time Service, the gateway's SNTP
time) and fixes the offset at the first sync after boot, so a reading resent
later, through any gateway, has exactly the same time. Readings are kept on
the XIAO until the engine has them (below), so they may arrive minutes or
hours after they were measured. `sent_at` is the gateway's own clock, `0` if
it has none yet; the engine doesn't depend on it.

## Signed readings

Types marked signed in the engine's registry (`fetal_heart_rate`) are only
kept if the wearable signed them (SEC 04), so neither the gateway nor
anything between it and the engine can change or invent readings. The engine
drops a signed-type series without a valid signature and counts it in
`unverified` (the rest of the batch is kept; `202`).

- **Key:** each XIAO has a wearable certificate (CN = its serial) from the
  wearable CA, made with `pki/make-certs.sh wearable <serial>`. The XIAO
  shows it to the gateway in every secure-pairing handshake, and the gateway
  forwards it right away with `POST /v1/wearables` (below). The engine checks
  it was issued by the wearable CA (`SONIC_WEARABLE_CA`) and names that
  serial, and keeps it. So the engine only needs the wearable CA installed;
  a new XIAO works without any setup. A certificates directory
  (`SONIC_WEARABLE_CERTS_DIR`, default `pki/out/wearables`) can pre-load
  certificates.
- **Readings before the certificate:** signed readings from a XIAO whose
  certificate the engine doesn't have yet are **held** (counted in `held`),
  then checked and stored when it arrives; after an hour
  (`SONIC_HOLD_UNVERIFIED_S`) they are dropped.
- **What is signed:** ECDSA P-256 with SHA-256, DER, base64 in `sig`, over
  `"SonicFHR1"` followed by the batch as the XIAO sent it, little-endian:

  | Bytes | Field |
  |---|---|
  | 1 | version, `2` |
  | 4 | `seq` |
  | 8 | `t0` (signed) |
  | 2 | `dt_ms` |
  | 1 | number of values, 1–5 |
  | 1 | flags: `1` if `simulated` is true, else `0` |
  | 1 each | the values as whole bpm, 0–255 (`null` is not a XIAO value) |

  So `simulated` can't be removed or flipped on the way, and a series
  without it isn't a XIAO batch (it fails the check).

  The engine rebuilds these bytes from the JSON. `common/fhr_wire` (C) and
  `integration_engine/src/sonic_engine/signing.py` (Python) are tested
  against the same bytes.
- **Turning it off** for development: `SONIC_REQUIRE_SIGNATURES=0` accepts
  unsigned series. A signature that is present must still be valid.

### `POST /v1/wearables`

Same mutual TLS as `/v1/ingest`. Body:

```json
{ "serial": "7BA7BD6C04540382", "cert": "<base64 DER certificate>" }
```

| Status | Meaning | Gateway does |
|---|---|---|
| `200` | Stored (or already had it): `{"serial", "new", "released", "unverified"}`, `released` = held readings now stored | Free its certificate slot |
| `422` | Not a wearable-CA certificate for that serial | Log an error, free the slot |
| `401` / `5xx` / no response | As for batches | Retry with the batch backoff |

The gateway has one slot for this (handshakes run one at a time); if it is
still busy when the next XIAO pairs, the waiting certificate is dropped and
its XIAO sends it again on its next connection.

## Delivery: XIAO → gateway → engine

The XIAO keeps every reading until the engine has it (up to 3 hours,
`CONFIG_WEARABLE_FHR_BUFFER_SECS`), which covers disconnections and roaming
(SRS 04/05):

1. The XIAO sends numbered 5-reading batches. **The newest goes first**, as
   soon as it is complete, so the current heart rate is never stuck behind a
   backlog; the backlog follows newest to oldest, so the recent past fills
   in first. At most 20 readings wait for acknowledgement, and the backlog
   always leaves room for the next live batch.
2. The gateway posts them. Only when the engine answers `2xx` (or rejects the
   POST for good) does it acknowledge each batch to the XIAO, which then
   frees them.
3. If an acknowledgement never arrives (gateway lost power, connection
   dropped, XIAO moved to another gateway), the XIAO sends those readings
   again on its next connection, or when that batch has gone 30 s without
   an acknowledgement (timed per batch, so live data being acknowledged
   doesn't hold back a lost one). The engine stores each value once (keyed by serial,
   type and time, [Idempotency](#idempotency)), so a resend changes
   nothing, and readings may arrive in any order.

The engine also forwards to the hospital newest first.

If the buffer fills (engine unreachable for longer than that), the XIAO
drops its oldest readings.

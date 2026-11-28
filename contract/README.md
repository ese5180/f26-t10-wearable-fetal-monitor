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
| Sender | The gateway's uplink thread, about every 60 s while any XIAO has data (Kconfig) |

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
{ "batch_id": "F4CE36A0B1C2-3-128", "accepted": 24, "duplicates": 0, "dropped": 1, "unknown_types": [] }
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

**Series** of evenly spaced values: `{ "type", "t0", "dt_ms", "v": [ ... ] }`.
Value *i* was measured at `t0 + i × dt_ms`. `null` means no value for that
slot (sensor lost contact, value out of range); the engine skips it.

| Field | Type | Meaning |
|---|---|---|
| `type` | string | Key into the [type registry](#type-registry) (lowercase, `a-z0-9_`) |
| `t`, `t0` | int | Unix time in milliseconds (UTC): when the gateway received the value ([Timestamps](#timestamps)) |
| `dt_ms` | int | Spacing of a series, 100 ms to 1 h |
| `v` | number, or array of number/null | Value(s), in the **unit from the registry** (units are not repeated in the batch) |
| `q` | int 0–100, or array | Optional signal quality, same shape as `v` (planned for ultrasound data) |

The gateway downsamples before sending (default: one fetal heart rate value per
5 s, from the most recent notification in each slot), so a series is usually
12 values per minute per XIAO.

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
| `fetal_heart_rate` | `/min` | 50–240 | XIAO's BLE Heart Rate Service: its value is fetal bpm (**simulated** for now) | `Observation`, category `vital-signs`, LOINC **55283-6** "Fetal Heart rate" (in OpenEMR: Observation form, via `emr-demo/oe-module-sonic`) |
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
  without one), `effectiveDateTime` = the first value's time;
- **the summary:** one `Observation` per window (default 60 s) with
  `valueQuantity`, the median of the window's values, at the window's start.
  EHRs store each reading as a chart row, and one every second would bury the
  clinician.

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

Every time in a batch is the gateway's clock (SNTP) at the moment it received
the value. Bluetooth notifications reach the gateway within moments of being
sent, and nothing is buffered on the XIAO, so that's when it was measured.
Values the XIAO produces while disconnected are never sent; a gap in the data
is a gap in the connection. If the gateway has no time yet (no SNTP since
boot), it drops values rather than sending wrong times.

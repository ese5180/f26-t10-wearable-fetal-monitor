# oe-module-sonic: fetal heart rate in OpenEMR

OpenEMR 8.5's FHIR API can only write Observations into its **vitals** form,
which has no fetal heart rate field: the closest is *Pulse*, which would
show a fetal heart rate as the mother's pulse. This module stores fetal
heart rate where OpenEMR can keep it under its own code and label: the
**Observation** encounter form.

In the chart: the patient's "Continuous fetal monitoring" encounter has an
*Observation Form* listing every reading:

| Code | Description | Date | Value | Unit | Status | Type |
|---|---|---|---|---|---|---|
| LOINC:55283-6 | Fetal Heart rate | 2026-11-27 09:14 | 142 | /min | final | vital-signs |

Plus the **live trace**: every value (one a second) in the module's own
table `sonic_fhr_trace`, shown in two places, both drawn with OpenEMR's
bundled dygraphs (the library its vitals trends use), normal baseline
110-160 bpm shaded, gaps where there was no signal:

- a **Fetal Heart Rate card** on the patient dashboard, first in the main
  column. With no wearable linked it has a field for the wearable's serial
  (16 characters, 0-9 A-F, on the wearable's label; a barcode scanner that
  types works too) and **Link wearable**. Once linked: which wearable and
  since when, the latest value and its age, the last 10 minutes refreshing
  every 5 s, and **Unlink**;
- its **Full trace** button opens the full page in its own tab (like the
  Vitals card's "Trend"): 10 min to 12 h windows, zoom, live updates.

This follows how hospitals show fetal monitoring: the live strip is one
click from the patient's chart, while the EHR's documentation holds periodic
values (here, the per-minute summary rows).

## Which wearable is on which patient

OpenEMR is the source of truth. Linking and unlinking on the card
(`public/assignment.php`: logged-in users with write access to the medical
record, CSRF protected) records each association in `sonic_device_assignment`:
patient, serial, start, end, who linked and unlinked it. Rows are never
deleted, so late data is attributed to whoever wore the wearable at the time.
A wearable can be on one patient at a time, a patient can have one wearable.

The integration engine reads them every 15 s from **`GET
/fhir/DeviceAssociation`** (`src/DeviceAssociationController.php`), FHIR's
resource for this: `device.identifier` (the serial), `subject` (the patient),
`period`. It needs the scope `system/DeviceAssociation.read`, which the module
adds to OpenEMR's scope list (system scopes must be on).

## How

`src/Bootstrap.php` takes over OpenEMR's `POST /fhir/Observation` route
(modules may replace routes through `RestApiCreateEvent`):

- An Observation with LOINC **55283-6** (`FetalObservationController::CODES`)
  is validated and saved with OpenEMR's own `ObservationService`, the code
  behind the Observation form's screens. One form per encounter and code
  holds all its readings. A repeat of the same patient, encounter, code and
  time returns the stored reading (200) instead of a second copy.
- An Observation with 55283-6 and **`valueSampledData`** (the engine's live
  trace) has each value stored in `sonic_fhr_trace` (`src/TraceTable.php`),
  keyed by patient, code and time, so resent values are stored once. Up to
  600 values per Observation; `E`/`L`/`U` and out-of-range values skipped.
- Any other Observation goes to OpenEMR's original handler, unchanged.
- `src/Bootstrap.php` adds the card through OpenEMR's dashboard
  `SectionEvent` (template `templates/fhr_card.html.twig`, registered as
  `@sonic`).
- `public/trace.php` (the page) and `public/trace_data.php` (its JSON) load
  OpenEMR's `globals.php`: logged-in users only, `patients/med` ACL. They,
  and the card's link/unlink (`public/assignment.php`), take the patient as a
  `pid` parameter (`src/PagePatient.php`), not the session's patient, which
  one browser shares across all its tabs: an open chart keeps its patient,
  and Unlink can't hit whoever was opened since. Several traces can be open
  at once, e.g. `public/trace.php?pid=1` ... `?pid=4` in separate tabs.

**Security is OpenEMR's, unchanged:** the route keeps its path, so OpenEMR
still requires `system/Observation.write` (or the user/patient equivalent)
before the module runs, and the module re-checks the same `encounters/notes`
ACL as OpenEMR's handler. The label and unit stored come from the module,
not from the caller.

Rules for a stored Observation: category `vital-signs`; status final,
amended, corrected or preliminary; `subject` Patient/<uuid>; `encounter`
Encounter/<uuid> of that patient; `effectiveDateTime` with a time zone;
`valueQuantity` in `/min` (also accepted: `1/min`, `bpm`, `beats/min`),
30-300. Anything else: 400 OperationOutcome saying what is wrong.

## Install

`emr-demo/docker-compose.yml` mounts this directory into the container at
`interface/modules/custom_modules/oe-module-sonic`. The trace table is created
on first use (and by `table.sql` when the Module Manager installs it). Then, once, in OpenEMR:
**Admin → Modules → Manage Modules → Unregistered → Register**, then
**Install** and **Enable**. (For the demo database this was done directly in
the `modules` table, the same rows the Module Manager writes.)

Disabling the module restores OpenEMR's behaviour: fetal heart rate is then
rejected (400), and the integration engine marks those readings failed rather
than storing them as pulse.

## Adding a code

Add it to `FetalObservationController::CODES` (LOINC code → label, unit,
range) and to the engine's `registry.py`. The container mounts this
directory, so a change takes effect without rebuilding (restart the
container if PHP's opcache keeps the old code).

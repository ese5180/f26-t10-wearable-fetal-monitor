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

## How

`src/Bootstrap.php` takes over OpenEMR's `POST /fhir/Observation` route
(modules may replace routes through `RestApiCreateEvent`):

- An Observation with LOINC **55283-6** (`FetalObservationController::CODES`)
  is validated and saved with OpenEMR's own `ObservationService`, the code
  behind the Observation form's screens. One form per encounter and code
  holds all its readings. A repeat of the same patient, encounter, code and
  time returns the stored reading (200) instead of a second copy.
- Any other Observation goes to OpenEMR's original handler, unchanged.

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
`interface/modules/custom_modules/oe-module-sonic`. Then, once, in OpenEMR:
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

<?php

/**
 * Stores FHIR Observations that OpenEMR's vitals form has no field for
 * (fetal heart rate) in OpenEMR's Observation encounter form, under their own
 * LOINC code and label, so they are never shown as the patient's pulse.
 *
 * Accepts what OpenEMR's vitals path accepts, with the same rules:
 *   - category vital-signs; LOINC code from self::CODES
 *   - subject Patient/<uuid>, encounter Encounter/<uuid> of that patient
 *   - effectiveDateTime (with a time zone offset)
 *   - valueQuantity in the code's unit, within its range
 * One Observation form per encounter and code holds all its readings, so a
 * day of monitoring is one table in the chart. A second POST for the same
 * patient, encounter, code and time returns the stored reading (200) instead
 * of storing it twice.
 *
 * Simulated readings (the wearable's built-in simulator, labelled by the
 * engine with meta.security HTEST, "test health data") are stored and shown
 * as simulated: "(simulated)" in the Observation form's description, a
 * simulated flag in the trace table.
 *
 * Two kinds, by value:
 *   - valueQuantity: a summary reading (one a minute from the engine), stored
 *     in the Observation form as described above;
 *   - valueSampledData: a piece of the live trace (one value a second), each
 *     value stored in this module's trace table (TraceTable), shown on the
 *     "Fetal Heart Rate" chart page. Values already stored are kept.
 *
 * Responses: 201/200 {"resourceType": "Observation", "id": <id>};
 * 400 OperationOutcome when the Observation breaks a rule above.
 */

declare(strict_types=1);

namespace OpenEMR\Modules\Sonic;

use OpenEMR\Common\Database\QueryUtils;
use OpenEMR\Common\Http\HttpRestRequest;
use OpenEMR\Common\Uuid\UuidRegistry;
use OpenEMR\Core\OEGlobalsBag;
use OpenEMR\RestControllers\Config\RestConfig;
use OpenEMR\Services\FHIR\FhirCodeSystemConstants;
use OpenEMR\Services\FHIR\FhirDateTimeParser;
use OpenEMR\Services\ObservationService;
use Symfony\Component\HttpFoundation\JsonResponse;

class FetalObservationController
{
    /**
     * LOINC codes this module stores: label shown in the chart, UCUM unit,
     * accepted range. Fetal heart rate starts at 0: in the live trace 0 means
     * the wearable detected no heart rate, and low readings are never dropped.
     */
    public const CODES = [
        '55283-6' => ['description' => 'Fetal Heart rate', 'unit' => '/min', 'min' => 0.0, 'max' => 300.0],
    ];

    private const UNIT_ALIASES = ['1/min' => '/min', 'bpm' => '/min', 'beats/min' => '/min', '{beats}/min' => '/min'];
    private const STATUSES = ['final', 'amended', 'corrected', 'preliminary'];
    private const OB_TYPE = 'vital-signs';
    private const MAX_BODY_BYTES = 65536;
    private const MAX_TRACE_POINTS = 600;
    /** meta.security label the engine puts on simulated readings */
    private const ACT_REASON = 'http://terminology.hl7.org/CodeSystem/v3-ActReason';
    private const SIMULATED_SUFFIX = ' (simulated)';

    public function post(HttpRestRequest $request, OEGlobalsBag $globalsBag, callable $core): mixed
    {
        $length = $request->headers->get('Content-Length');
        if (is_string($length) && ctype_digit($length) && (int) $length > self::MAX_BODY_BYTES) {
            return $core($request, $globalsBag); // core applies its own size limit
        }
        $body = (string) $request->getContent();
        $json = strlen($body) <= self::MAX_BODY_BYTES ? json_decode($body, true) : null;
        $code = is_array($json) ? self::storedCode($json) : null;
        if ($code === null) {
            // Not ours: OpenEMR's handler, which re-reads the (buffered) body
            return $core($request, $globalsBag);
        }

        // Same access control as OpenEMR's Observation write
        RestConfig::request_authorization_check($request, 'encounters', 'notes');

        $isTrace = isset($json['valueSampledData']);
        $parsed = $isTrace ? self::parseTrace($json, $code) : self::parse($json, $code);
        if (is_string($parsed)) {
            return self::outcome(400, 'invalid', $parsed);
        }

        $pid = QueryUtils::fetchSingleValue(
            'SELECT pid FROM patient_data WHERE uuid = ?',
            'pid',
            [UuidRegistry::uuidToBytes($parsed['patient_uuid'])]
        );
        if (empty($pid)) {
            return self::outcome(400, 'not-found', 'Observation.subject: no such Patient');
        }
        $encounter = QueryUtils::fetchSingleValue(
            'SELECT encounter FROM form_encounter WHERE uuid = ? AND pid = ?',
            'encounter',
            [UuidRegistry::uuidToBytes($parsed['encounter_uuid']), $pid]
        );
        if (empty($encounter)) {
            return self::outcome(400, 'not-found', 'Observation.encounter: no such Encounter for this patient');
        }

        if ($isTrace) {
            // Table DDL commits implicitly, so before any transaction
            TraceTable::ensure();
            TraceTable::insert((int) $pid, (int) $encounter, 'LOINC:' . $code, $parsed['points'], $parsed['simulated']);
            return new JsonResponse(
                ['resourceType' => 'Observation', 'id' => 'trace-' . $pid . '-' . $parsed['points'][0][0]],
                201,
                ['Content-Type' => 'application/fhir+json']
            );
        }

        $session = $request->getSession();
        $user = (string) ($session->get('authUser') ?? '');
        $group = (string) ($session->get('authProvider') ?: 'Default');
        $storedCode = 'LOINC:' . $code;

        [$uuid, $created] = QueryUtils::inTransaction(function () use ($pid, $encounter, $storedCode, $parsed, $user, $group): array {
            // Writers for this encounter queue here, so two identical POSTs
            // can't both miss the duplicate check (as OpenEMR's vitals path does)
            QueryUtils::querySingleRow(
                'SELECT encounter FROM form_encounter WHERE encounter = ? AND pid = ? FOR UPDATE',
                [$encounter, $pid]
            );
            // Same minute, same kind: a simulated and a measured reading of
            // one minute are two rows (the description tells them apart)
            $existing = QueryUtils::querySingleRow(
                'SELECT uuid FROM form_observation WHERE pid = ? AND encounter = ? AND code = ? AND date = ?'
                . ' AND description = ? AND activity = 1 AND parent_observation_id IS NULL LIMIT 1',
                [$pid, $encounter, $storedCode, $parsed['date'], $parsed['description']]
            );
            if (!empty($existing['uuid'])) {
                return [UuidRegistry::uuidToString($existing['uuid']), false];
            }
            // The encounter's form for this code, if it has one that isn't deleted
            $formId = QueryUtils::fetchSingleValue(
                'SELECT fo.form_id FROM form_observation fo'
                . ' JOIN forms f ON f.form_id = fo.form_id AND f.formdir = ? AND f.deleted = 0'
                . '   AND f.pid = fo.pid AND f.encounter = fo.encounter'
                . ' WHERE fo.pid = ? AND fo.encounter = ? AND fo.code = ? AND fo.activity = 1'
                . ' ORDER BY fo.id LIMIT 1',
                'form_id',
                [ObservationService::FORM_DIR, $pid, $encounter, $storedCode]
            );
            $service = new ObservationService();
            $observation = array_merge($service->getNewObservationTemplate(), [
                'form_id' => $formId ?: 0, // 0: saveObservation adds a new form to the encounter
                'pid' => $pid,
                'encounter' => $encounter,
                'user' => $user,
                'groupname' => $group,
                'authorized' => 1,
                'code' => $storedCode,
                'code_type' => 'LOINC',
                'description' => $parsed['description'],
                'ob_value' => $parsed['value'],
                'ob_unit' => $parsed['unit'],
                'ob_status' => $parsed['status'],
                'ob_type' => self::OB_TYPE,
                'date' => $parsed['date'],
            ]);
            $saved = $service->saveObservation($observation);
            $savedUuid = $saved['uuid'] ?? '';
            if (is_string($savedUuid) && strlen($savedUuid) === 16) {
                $savedUuid = UuidRegistry::uuidToString($savedUuid);
            }
            return [(string) $savedUuid, true];
        });

        return new JsonResponse(
            ['resourceType' => 'Observation', 'id' => $uuid],
            $created ? 201 : 200,
            ['Content-Type' => 'application/fhir+json']
        );
    }

    /** The LOINC code this module stores, if the body is an Observation carrying one. */
    public static function storedCode(array $json): ?string
    {
        if (($json['resourceType'] ?? null) !== 'Observation') {
            return null;
        }
        foreach (($json['code']['coding'] ?? []) as $coding) {
            if (
                is_array($coding)
                && ($coding['system'] ?? null) === FhirCodeSystemConstants::LOINC
                && is_string($coding['code'] ?? null)
                && isset(self::CODES[$coding['code']])
            ) {
                return $coding['code'];
            }
        }
        return null;
    }

    /**
     * Validated fields, or the reason the Observation can't be stored.
     *
     * @return array<string, string>|string
     */
    public static function parse(array $json, string $code): array|string
    {
        $spec = self::CODES[$code];
        $common = self::parseCommon($json);
        if (is_string($common)) {
            return $common;
        }
        $date = $common['date'];

        $quantity = $json['valueQuantity'] ?? null;
        $value = is_array($quantity) ? ($quantity['value'] ?? null) : null;
        if (!is_int($value) && !is_float($value)) {
            return 'Observation.valueQuantity.value must be a number';
        }
        $unit = self::unit($quantity);
        if ($unit !== $spec['unit']) {
            return 'Observation.valueQuantity must be in "' . $spec['unit'] . '", not "' . $unit . '"';
        }
        if ($value < $spec['min'] || $value > $spec['max']) {
            return 'Observation.valueQuantity.value ' . $value . ' is outside ' . $spec['min'] . '-' . $spec['max'];
        }

        return [
            'patient_uuid' => $common['patient_uuid'],
            'encounter_uuid' => $common['encounter_uuid'],
            'date' => $date,
            'status' => $common['status'],
            // Label and unit come from this module, not from the client
            'description' => $spec['description'] . ($common['simulated'] ? self::SIMULATED_SUFFIX : ''),
            'unit' => $spec['unit'],
            'value' => rtrim(rtrim(number_format((float) $value, 2, '.', ''), '0'), '.'),
        ];
    }

    /**
     * A live trace piece: FHIR SampledData, value i = origin + factor * data[i]
     * at effectiveDateTime + i * period ms. "E", "L", "U" (no value) are skipped,
     * as are values outside the code's range.
     *
     * @return array<string, mixed>|string
     */
    public static function parseTrace(array $json, string $code): array|string
    {
        $spec = self::CODES[$code];
        $common = self::parseCommon($json);
        if (is_string($common)) {
            return $common;
        }
        try {
            $start = FhirDateTimeParser::toDateTimeImmutable($json['effectiveDateTime'] ?? null, 'Observation.effectiveDateTime');
        } catch (\InvalidArgumentException $e) {
            return $e->getMessage();
        }
        if ($start === null) {
            return 'Observation.effectiveDateTime is required';
        }
        $startMs = $start->getTimestamp() * 1000 + (int) $start->format('v');

        $sd = $json['valueSampledData'];
        if (!is_array($sd)) {
            return 'Observation.valueSampledData must be an object';
        }
        $origin = $sd['origin'] ?? null;
        $originValue = is_array($origin) ? ($origin['value'] ?? null) : null;
        if (!is_int($originValue) && !is_float($originValue)) {
            return 'Observation.valueSampledData.origin.value must be a number';
        }
        if (self::unit($origin) !== $spec['unit']) {
            return 'Observation.valueSampledData.origin must be in "' . $spec['unit'] . '"';
        }
        $factor = $sd['factor'] ?? 1;
        $period = $sd['period'] ?? null;
        if ((!is_int($factor) && !is_float($factor)) || (!is_int($period) && !is_float($period))
            || $period < 100 || $period > 60000 || ($sd['dimensions'] ?? null) !== 1) {
            return 'Observation.valueSampledData needs period 100-60000 ms, dimensions 1 and a numeric factor';
        }
        $tokens = preg_split('/\s+/', trim((string) ($sd['data'] ?? '')), -1, PREG_SPLIT_NO_EMPTY);
        if ($tokens === false || $tokens === [] || count($tokens) > self::MAX_TRACE_POINTS) {
            return 'Observation.valueSampledData.data must have 1-' . self::MAX_TRACE_POINTS . ' values';
        }

        $points = [];
        foreach ($tokens as $i => $token) {
            if (!is_numeric($token)) {
                continue; // E, L, U: no value for this slot
            }
            $value = $originValue + $factor * (float) $token;
            if ($value < $spec['min'] || $value > $spec['max']) {
                continue;
            }
            $points[] = [$startMs + (int) round($i * $period), round($value, 1)];
        }
        if ($points === []) {
            return 'Observation.valueSampledData has no values in range';
        }

        return [
            'patient_uuid' => $common['patient_uuid'],
            'encounter_uuid' => $common['encounter_uuid'],
            'points' => $points,
            'simulated' => $common['simulated'],
        ];
    }

    /**
     * Category, status, subject, encounter, effectiveDateTime, simulated: the
     * same for both kinds.
     *
     * @return array<string, string|bool>|string
     */
    private static function parseCommon(array $json): array|string
    {
        $categories = [];
        foreach (($json['category'] ?? []) as $concept) {
            foreach (($concept['coding'] ?? []) as $coding) {
                if (($coding['system'] ?? null) === FhirCodeSystemConstants::HL7_OBSERVATION_CATEGORY) {
                    $categories[] = $coding['code'] ?? null;
                }
            }
        }
        if (!in_array('vital-signs', $categories, true)) {
            return 'Observation.category must include "vital-signs" from ' . FhirCodeSystemConstants::HL7_OBSERVATION_CATEGORY;
        }

        $status = $json['status'] ?? null;
        if (!in_array($status, self::STATUSES, true)) {
            return 'Observation.status must be one of ' . implode(', ', self::STATUSES);
        }

        $patient = self::referenceUuid($json['subject'] ?? null, 'Patient');
        if ($patient === null) {
            return 'Observation.subject must reference a Patient (Patient/<id>)';
        }
        $encounter = self::referenceUuid($json['encounter'] ?? null, 'Encounter');
        if ($encounter === null) {
            return 'Observation.encounter must reference an Encounter (Encounter/<id>); readings are filed under an encounter';
        }

        try {
            $date = FhirDateTimeParser::toDbDateTime($json['effectiveDateTime'] ?? null, 'Observation.effectiveDateTime');
        } catch (\InvalidArgumentException $e) {
            return $e->getMessage();
        }
        if ($date === null) {
            return 'Observation.effectiveDateTime is required';
        }

        return [
            'patient_uuid' => $patient,
            'encounter_uuid' => $encounter,
            'date' => $date,
            'status' => $status,
            'simulated' => self::isSimulated($json),
        ];
    }

    /** Labelled as test data (meta.security HTEST): a simulated reading. */
    private static function isSimulated(array $json): bool
    {
        $labels = $json['meta']['security'] ?? [];
        foreach (is_array($labels) ? $labels : [] as $coding) {
            if (
                is_array($coding)
                && ($coding['system'] ?? null) === self::ACT_REASON
                && ($coding['code'] ?? null) === 'HTEST'
            ) {
                return true;
            }
        }
        return false;
    }

    /** UCUM unit of a Quantity, with common spellings of /min normalised. */
    private static function unit(mixed $quantity): string
    {
        $unit = is_array($quantity) ? (string) ($quantity['code'] ?? $quantity['unit'] ?? '') : '';
        return self::UNIT_ALIASES[strtolower($unit)] ?? $unit;
    }

    private static function referenceUuid(mixed $reference, string $type): ?string
    {
        $ref = is_array($reference) ? ($reference['reference'] ?? null) : null;
        if (!is_string($ref) || !preg_match('#^' . $type . '/([0-9a-fA-F-]{36})$#', $ref, $m)) {
            return null;
        }
        return UuidRegistry::isValidStringUUID($m[1]) ? strtolower($m[1]) : null;
    }

    private static function outcome(int $status, string $code, string $message): JsonResponse
    {
        return new JsonResponse(
            [
                'resourceType' => 'OperationOutcome',
                'issue' => [['severity' => 'error', 'code' => $code, 'diagnostics' => $message]],
            ],
            $status,
            ['Content-Type' => 'application/fhir+json']
        );
    }
}

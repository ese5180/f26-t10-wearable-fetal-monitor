<?php

/**
 * GET /fhir/DeviceAssociation: every wearable-to-patient association, as
 * FHIR DeviceAssociation resources (the resource FHIR defines for this). The
 * integration engine syncs these to know whose data a wearable sends.
 *
 * Needs the system/DeviceAssociation.read scope (Bootstrap adds it to
 * OpenEMR's scope list) and the patients/demo ACL.
 *
 *   device:  {"identifier": {"system": "urn:sonic-squad:device-serial", "value": serial}}
 *   subject: Patient/<uuid>
 *   status:  attached
 *   period:  start, end (absent while the wearable is still on the patient)
 */

declare(strict_types=1);

namespace OpenEMR\Modules\Sonic;

use OpenEMR\Common\Http\HttpRestRequest;
use OpenEMR\Common\Uuid\UuidRegistry;
use OpenEMR\RestControllers\Config\RestConfig;
use Symfony\Component\HttpFoundation\JsonResponse;

class DeviceAssociationController
{
    public const DEVICE_ID_SYSTEM = 'urn:sonic-squad:device-serial';

    public function search(HttpRestRequest $request): JsonResponse
    {
        RestConfig::request_authorization_check($request, 'patients', 'demo');

        $entries = [];
        foreach (AssignmentTable::all() as $row) {
            $period = ['start' => self::isoUtc((int) $row['start_ms'])];
            if ($row['end_ms'] !== null) {
                $period['end'] = self::isoUtc((int) $row['end_ms']);
            }
            $entries[] = ['resource' => [
                'resourceType' => 'DeviceAssociation',
                'id' => 'sonic-' . $row['id'],
                'device' => ['identifier' => ['system' => self::DEVICE_ID_SYSTEM, 'value' => $row['serial']]],
                'subject' => ['reference' => 'Patient/' . UuidRegistry::uuidToString($row['puuid'])],
                'status' => ['coding' => [[
                    'system' => 'http://hl7.org/fhir/deviceassociation-status',
                    'code' => 'attached',
                ]]],
                'period' => $period,
            ]];
        }
        return new JsonResponse(
            ['resourceType' => 'Bundle', 'type' => 'searchset', 'total' => count($entries), 'entry' => $entries],
            200,
            ['Content-Type' => 'application/fhir+json']
        );
    }

    private static function isoUtc(int $ms): string
    {
        return gmdate('Y-m-d\TH:i:s', intdiv($ms, 1000)) . sprintf('.%03dZ', $ms % 1000);
    }
}

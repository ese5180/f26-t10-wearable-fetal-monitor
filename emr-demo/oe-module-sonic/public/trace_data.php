<?php

/**
 * JSON for the chart page: the current patient's fetal heart rate trace.
 *
 *   GET trace_data.php?from=<unix ms>[&to=<unix ms>]
 *   -> {"now": <unix ms>, "points": [[t_ms, bpm], ...]}  oldest first
 *
 * Logged-in OpenEMR users only (this script loads globals.php, which
 * requires a session), with the same ACL as the patient's medical record,
 * and only for the patient selected in that session.
 */

declare(strict_types=1);

require_once __DIR__ . '/../../../../globals.php';

use OpenEMR\Common\Acl\AclMain;
use OpenEMR\Modules\Sonic\TraceTable;

header('Content-Type: application/json');
header('Cache-Control: no-store');

function sonic_json_exit(int $status, array $body): void
{
    http_response_code($status);
    echo json_encode($body);
    exit;
}

if (!AclMain::aclCheckCore('patients', 'med')) {
    sonic_json_exit(403, ['error' => 'not allowed']);
}
$patient = (int) ($pid ?? 0);
if ($patient <= 0) {
    sonic_json_exit(400, ['error' => 'no patient selected']);
}

$now = (int) floor(microtime(true) * 1000);
$from = isset($_GET['from']) && ctype_digit((string) $_GET['from']) ? (int) $_GET['from'] : $now - 30 * 60 * 1000;
$to = isset($_GET['to']) && ctype_digit((string) $_GET['to']) ? (int) $_GET['to'] : $now + 60 * 1000;
// At most 24 h at a time (86,400 points at 1 s)
$from = max($from, $to - 24 * 3600 * 1000);

sonic_json_exit(200, [
    'now' => $now,
    'points' => TraceTable::fetch($patient, 'LOINC:55283-6', $from, $to, 90000),
]);

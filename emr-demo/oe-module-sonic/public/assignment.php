<?php

/**
 * Link or unlink a wearable for a patient (the dashboard card's buttons).
 * The patient is the form's pid, the one the card shows, never the session's:
 * a card left open after another patient was opened must not unlink them.
 *
 *   POST action=link&pid=<pid>&serial=<16 hex>&csrf_token=...
 *   POST action=unlink&pid=<pid>&csrf_token=...
 *   -> {"ok": true} or {"error": "..."}
 *
 * Logged-in users with write access to the medical record; CSRF protected.
 */

declare(strict_types=1);

require_once __DIR__ . '/../../../../globals.php';

use OpenEMR\Common\Acl\AclMain;
use OpenEMR\Common\Csrf\CsrfUtils;
use OpenEMR\Common\Session\SessionWrapperFactory;
use OpenEMR\Modules\Sonic\AssignmentTable;
use OpenEMR\Modules\Sonic\PagePatient;

header('Content-Type: application/json');
header('Cache-Control: no-store');

function sonic_assign_exit(int $status, array $body): void
{
    http_response_code($status);
    echo json_encode($body);
    exit;
}

$session = SessionWrapperFactory::getInstance()->getActiveSession();

if (($_SERVER['REQUEST_METHOD'] ?? '') !== 'POST') {
    sonic_assign_exit(405, ['error' => 'POST only']);
}
if (!CsrfUtils::verifyCsrfToken((string) ($_POST['csrf_token'] ?? ''), $session, 'sonic')) {
    sonic_assign_exit(403, ['error' => xl('Your session changed; reload the page and try again.')]);
}
if (!AclMain::aclCheckCore('patients', 'med', '', 'write')) {
    sonic_assign_exit(403, ['error' => xl('Not allowed to change this patient\'s record.')]);
}
$patient = PagePatient::fromParam($_POST['pid'] ?? null);
if ($patient <= 0) {
    sonic_assign_exit(400, ['error' => xl('No such patient; reload the page and try again.')]);
}
$user = (string) ($session->get('authUser') ?? '');

switch ($_POST['action'] ?? '') {
    case 'link':
        $serial = AssignmentTable::normalizeSerial((string) ($_POST['serial'] ?? ''));
        if ($serial === null) {
            sonic_assign_exit(400, ['error' => xl('A wearable serial is 16 characters, 0-9 and A-F.')]);
        }
        $error = AssignmentTable::link($patient, $serial, $user);
        if ($error !== null) {
            sonic_assign_exit(409, ['error' => $error]);
        }
        sonic_assign_exit(200, ['ok' => true]);
        // no break: exits
    case 'unlink':
        AssignmentTable::unlink($patient, $user);
        sonic_assign_exit(200, ['ok' => true]);
        // no break: exits
    default:
        sonic_assign_exit(400, ['error' => 'action must be link or unlink']);
}

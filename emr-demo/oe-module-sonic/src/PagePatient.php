<?php

/**
 * The patient a page or request is for, from its own "pid" parameter.
 *
 * Not OpenEMR's session patient: a browser has one session for all its tabs
 * (and Firefox one for all its private windows), and opening another patient
 * anywhere changes it, so a card or chart left open would start showing (or
 * unlinking) someone else. The card puts its patient's pid in every URL and
 * form instead. Access is the same as before: any user with the ACL the
 * caller checks could already select any patient.
 */

declare(strict_types=1);

namespace OpenEMR\Modules\Sonic;

use OpenEMR\Common\Database\QueryUtils;

class PagePatient
{
    /** The pid in $value if it is a patient that exists, else 0. */
    public static function fromParam(mixed $value): int
    {
        if (!is_string($value) || !ctype_digit($value) || strlen($value) > 18) {
            return 0;
        }
        $pid = (int) $value;
        if ($pid <= 0) {
            return 0;
        }
        $found = QueryUtils::fetchSingleValue('SELECT pid FROM patient_data WHERE pid = ?', 'pid', [$pid]);
        return $found !== null ? $pid : 0;
    }
}

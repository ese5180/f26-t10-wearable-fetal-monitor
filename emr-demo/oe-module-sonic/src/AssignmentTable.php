<?php

/**
 * Which wearable is on which patient, and when: OpenEMR is the source of
 * truth (the integration engine syncs it through GET /fhir/DeviceAssociation).
 *
 * A row is one association: patient, wearable serial, start, end (NULL while
 * it lasts), and who linked / unlinked it. Rows are never deleted, so the
 * engine can attribute late-arriving data to whoever wore the wearable then.
 * At most one open row per wearable and one per patient.
 */

declare(strict_types=1);

namespace OpenEMR\Modules\Sonic;

use OpenEMR\Common\Database\QueryUtils;

class AssignmentTable
{
    public const TABLE = 'sonic_device_assignment';

    /** The XIAO's Memfault serial: the nRF52840's 64-bit device id in hex. */
    public const SERIAL_PATTERN = '/^[0-9A-F]{16}$/';

    private const DDL = 'CREATE TABLE IF NOT EXISTS `sonic_device_assignment` (
        `id` BIGINT NOT NULL AUTO_INCREMENT,
        `pid` BIGINT NOT NULL,
        `serial` VARCHAR(32) NOT NULL,
        `start_ms` BIGINT NOT NULL,
        `end_ms` BIGINT NULL,
        `linked_by` VARCHAR(255) NOT NULL DEFAULT \'\',
        `unlinked_by` VARCHAR(255) NULL,
        PRIMARY KEY (`id`),
        KEY `serial_open` (`serial`, `end_ms`),
        KEY `pid_open` (`pid`, `end_ms`)
    ) ENGINE=InnoDB';

    private static bool $ensured = false;

    /** Create the table if needed. DDL commits implicitly: call outside transactions. */
    public static function ensure(): void
    {
        if (!self::$ensured) {
            QueryUtils::sqlStatementThrowException(self::DDL, []);
            self::$ensured = true;
        }
    }

    /** Uppercase, no spaces; null if it isn't a serial. */
    public static function normalizeSerial(string $serial): ?string
    {
        $serial = strtoupper(preg_replace('/\s+/', '', $serial) ?? '');
        return preg_match(self::SERIAL_PATTERN, $serial) ? $serial : null;
    }

    /** @return array<string, mixed>|null the patient's open association */
    public static function current(int $pid): ?array
    {
        self::ensure();
        $row = QueryUtils::querySingleRow(
            'SELECT * FROM `' . self::TABLE . '` WHERE `pid` = ? AND `end_ms` IS NULL ORDER BY `id` DESC LIMIT 1',
            [$pid]
        );
        return is_array($row) ? $row : null;
    }

    /** Link a wearable to a patient. Returns null, or why it can't be linked. */
    public static function link(int $pid, string $serial, string $user): ?string
    {
        self::ensure();
        return QueryUtils::inTransaction(function () use ($pid, $serial, $user): ?string {
            // Lock the open rows for this wearable and this patient so two
            // nurses can't link at the same moment
            $open = QueryUtils::fetchRecords(
                'SELECT `pid`, `serial` FROM `' . self::TABLE . '`'
                . ' WHERE `end_ms` IS NULL AND (`serial` = ? OR `pid` = ?) FOR UPDATE',
                [$serial, $pid]
            );
            foreach ($open as $row) {
                if ((int) $row['pid'] === $pid && $row['serial'] === $serial) {
                    return null; // already linked
                }
                if ($row['serial'] === $serial) {
                    return xl('This wearable is linked to another patient. Unlink it there first.');
                }
                return xl('This patient already has a wearable linked. Unlink it first.');
            }
            QueryUtils::sqlStatementThrowException(
                'INSERT INTO `' . self::TABLE . '` (`pid`, `serial`, `start_ms`, `linked_by`) VALUES (?, ?, ?, ?)',
                [$pid, $serial, self::nowMs(), $user]
            );
            return null;
        });
    }

    /** End the patient's open association, if any. */
    public static function unlink(int $pid, string $user): void
    {
        self::ensure();
        QueryUtils::sqlStatementThrowException(
            'UPDATE `' . self::TABLE . '` SET `end_ms` = ?, `unlinked_by` = ? WHERE `pid` = ? AND `end_ms` IS NULL',
            [self::nowMs(), $user, $pid]
        );
    }

    /**
     * Every association, with the patient's FHIR id (uuid).
     *
     * @return array<int, array<string, mixed>>
     */
    public static function all(): array
    {
        self::ensure();
        return QueryUtils::fetchRecords(
            'SELECT a.`id`, a.`serial`, a.`start_ms`, a.`end_ms`, p.`uuid` AS `puuid`'
            . ' FROM `' . self::TABLE . '` a JOIN `patient_data` p ON p.`pid` = a.`pid`'
            . ' ORDER BY a.`id`',
            []
        );
    }

    public static function nowMs(): int
    {
        return (int) floor(microtime(true) * 1000);
    }
}

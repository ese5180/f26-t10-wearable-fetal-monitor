<?php

/**
 * The live fetal heart rate trace: one row per value (one a second from the
 * wearable), in this module's own table. OpenEMR's forms have no place for a
 * series; the per-minute summaries stay in the Observation form.
 *
 * Times are Unix milliseconds (UTC); the chart page shows them in the
 * viewer's time zone. (pid, code, t_ms) is unique, so a resent value is
 * stored once. simulated = 1: from the wearable's simulator, not measured.
 */

declare(strict_types=1);

namespace OpenEMR\Modules\Sonic;

use OpenEMR\Common\Database\QueryUtils;

class TraceTable
{
    public const TABLE = 'sonic_fhr_trace';

    /** Same as table.sql (used when the Module Manager installs the module). */
    private const DDL = 'CREATE TABLE IF NOT EXISTS `sonic_fhr_trace` (
        `id` BIGINT NOT NULL AUTO_INCREMENT,
        `pid` BIGINT NOT NULL,
        `encounter` BIGINT NOT NULL,
        `code` VARCHAR(32) NOT NULL,
        `t_ms` BIGINT NOT NULL,
        `value` DECIMAL(5,1) NOT NULL,
        `simulated` TINYINT(1) NOT NULL DEFAULT 0,
        `created` DATETIME NOT NULL DEFAULT CURRENT_TIMESTAMP,
        PRIMARY KEY (`id`),
        UNIQUE KEY `pid_code_t` (`pid`, `code`, `t_ms`),
        KEY `pid_t` (`pid`, `t_ms`)
    ) ENGINE=InnoDB';

    private static bool $ensured = false;

    /** Create the table if needed. DDL commits implicitly: call outside transactions. */
    public static function ensure(): void
    {
        if (!self::$ensured) {
            QueryUtils::sqlStatementThrowException(self::DDL, []);
            // Tables from before simulated readings were marked
            $has = QueryUtils::fetchSingleValue(
                'SELECT COUNT(*) AS n FROM information_schema.COLUMNS'
                . ' WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = ? AND COLUMN_NAME = ?',
                'n',
                [self::TABLE, 'simulated']
            );
            if ((int) $has === 0) {
                QueryUtils::sqlStatementThrowException(
                    'ALTER TABLE `' . self::TABLE . '` ADD COLUMN `simulated` TINYINT(1) NOT NULL DEFAULT 0 AFTER `value`',
                    []
                );
            }
            self::$ensured = true;
        }
    }

    /**
     * Values already stored (same patient, code and time) are left as they are.
     *
     * @param array<int, array{0: int, 1: float}> $points [t_ms, value]
     * @return int points given
     */
    public static function insert(int $pid, int $encounter, string $code, array $points, bool $simulated = false): int
    {
        if ($points === []) {
            return 0;
        }
        self::ensure();
        // Batches of 100 rows per statement
        foreach (array_chunk($points, 100) as $chunk) {
            $sql = 'INSERT IGNORE INTO `' . self::TABLE . '` (`pid`, `encounter`, `code`, `t_ms`, `value`, `simulated`) VALUES '
                . implode(',', array_fill(0, count($chunk), '(?, ?, ?, ?, ?, ?)'));
            $binds = [];
            foreach ($chunk as [$t, $v]) {
                array_push($binds, $pid, $encounter, $code, $t, $v, $simulated ? 1 : 0);
            }
            QueryUtils::sqlStatementThrowException($sql, $binds);
        }
        return count($points);
    }

    /** The patient has any trace (the dashboard card is only shown then). */
    public static function hasData(int $pid, string $code): bool
    {
        self::ensure();
        return QueryUtils::fetchSingleValue(
            'SELECT 1 AS found FROM `' . self::TABLE . '` WHERE `pid` = ? AND `code` = ? LIMIT 1',
            'found',
            [$pid, $code]
        ) !== null;
    }

    /**
     * Points for a patient between two times, oldest first: [t_ms, value,
     * simulated (0/1)].
     *
     * @return array<int, array{0: int, 1: float, 2: int}>
     */
    public static function fetch(int $pid, string $code, int $fromMs, int $toMs, int $limit): array
    {
        self::ensure();
        $rows = QueryUtils::fetchRecords(
            'SELECT `t_ms`, `value`, `simulated` FROM `' . self::TABLE . '`'
            . ' WHERE `pid` = ? AND `code` = ? AND `t_ms` >= ? AND `t_ms` <= ?'
            . ' ORDER BY `t_ms` DESC LIMIT ' . max(1, min($limit, 100000)),
            [$pid, $code, $fromMs, $toMs]
        );
        $points = array_map(
            static fn(array $r): array => [(int) $r['t_ms'], (float) $r['value'], (int) $r['simulated']],
            $rows
        );
        return array_reverse($points);
    }
}

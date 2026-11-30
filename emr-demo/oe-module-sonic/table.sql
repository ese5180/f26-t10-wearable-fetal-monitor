-- Run by OpenEMR's Module Manager when the module is installed. The module
-- also creates the table on first use (src/TraceTable.php), so a module
-- enabled without "Install" works too.
#IfNotTable sonic_fhr_trace
CREATE TABLE IF NOT EXISTS `sonic_fhr_trace` (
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
) ENGINE=InnoDB;
#EndIf

#IfMissingColumn sonic_fhr_trace simulated
ALTER TABLE `sonic_fhr_trace` ADD COLUMN `simulated` TINYINT(1) NOT NULL DEFAULT 0 AFTER `value`;
#EndIf

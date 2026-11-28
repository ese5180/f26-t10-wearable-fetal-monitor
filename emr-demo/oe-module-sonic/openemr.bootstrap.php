<?php

/**
 * Sonic Squad fetal monitoring module: loaded by OpenEMR for every request
 * (web and API) while the module is enabled. See README.md.
 *
 * @var \OpenEMR\Core\ModulesClassLoader $classLoader
 * @var \Symfony\Component\EventDispatcher\EventDispatcherInterface $eventDispatcher
 */

declare(strict_types=1);

namespace OpenEMR\Modules\Sonic;

$classLoader->registerNamespaceIfNotExists('OpenEMR\\Modules\\Sonic\\', __DIR__ . DIRECTORY_SEPARATOR . 'src');

(new Bootstrap($eventDispatcher))->subscribeToEvents();

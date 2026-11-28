<?php

/**
 * Wraps OpenEMR's "POST /fhir/Observation" route. Observations whose LOINC
 * code is one this module stores (FetalObservationController::CODES) are
 * written to the Observation encounter form; every other Observation goes to
 * OpenEMR's own handler unchanged.
 *
 * The route keeps its place, path and therefore its authorization: OpenEMR
 * checks the caller's scope (e.g. system/Observation.write) before calling
 * any route handler, and the handler re-checks the encounters/notes ACL as
 * the core handler does.
 */

declare(strict_types=1);

namespace OpenEMR\Modules\Sonic;

use OpenEMR\Common\Http\HttpRestRequest;
use OpenEMR\Core\OEGlobalsBag;
use OpenEMR\Events\RestApiExtend\RestApiCreateEvent;
use Symfony\Component\EventDispatcher\EventDispatcherInterface;

class Bootstrap
{
    public const OBSERVATION_CREATE_ROUTE = 'POST /fhir/Observation';

    public function __construct(private readonly EventDispatcherInterface $eventDispatcher)
    {
    }

    public function subscribeToEvents(): void
    {
        $this->eventDispatcher->addListener(RestApiCreateEvent::EVENT_HANDLE, $this->wrapObservationCreate(...));
    }

    public function wrapObservationCreate(RestApiCreateEvent $event): RestApiCreateEvent
    {
        $core = $event->getFHIRRouteMap()[self::OBSERVATION_CREATE_ROUTE] ?? null;
        if (!is_callable($core)) {
            // OpenEMR changed its routes: leave them alone rather than guess.
            return $event;
        }
        $controller = new FetalObservationController();
        $event->addToFHIRRouteMap(
            self::OBSERVATION_CREATE_ROUTE,
            fn(HttpRestRequest $request, OEGlobalsBag $globalsBag) => $controller->post($request, $globalsBag, $core)
        );
        return $event;
    }
}

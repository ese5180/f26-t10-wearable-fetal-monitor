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
use OpenEMR\Common\Session\PatientSessionUtil;
use OpenEMR\Core\OEGlobalsBag;
use OpenEMR\Events\Core\TwigEnvironmentEvent;
use OpenEMR\Events\Patient\Summary\Card\CardModel;
use OpenEMR\Events\Patient\Summary\Card\SectionEvent;
use OpenEMR\Events\RestApiExtend\RestApiCreateEvent;
use OpenEMR\Events\RestApiExtend\RestApiScopeEvent;
use OpenEMR\Common\Csrf\CsrfUtils;
use OpenEMR\Common\Session\SessionWrapperFactory;
use Twig\Loader\FilesystemLoader;
use Symfony\Component\EventDispatcher\EventDispatcherInterface;

class Bootstrap
{
    public const OBSERVATION_CREATE_ROUTE = 'POST /fhir/Observation';
    public const ASSOCIATION_ROUTE = 'GET /fhir/DeviceAssociation';
    public const ASSOCIATION_SCOPE = 'system/DeviceAssociation.read';
    public const MODULE_PATH = '/interface/modules/custom_modules/oe-module-sonic';
    public const TWIG_NAMESPACE = 'sonic';
    public const CARD_ID = 'sonic_fhr_card';

    public function __construct(private readonly EventDispatcherInterface $eventDispatcher)
    {
    }

    public function subscribeToEvents(): void
    {
        $this->eventDispatcher->addListener(RestApiCreateEvent::EVENT_HANDLE, $this->wrapObservationCreate(...));
        $this->eventDispatcher->addListener(TwigEnvironmentEvent::EVENT_CREATED, $this->addTemplatePath(...));
        $this->eventDispatcher->addListener(SectionEvent::EVENT_HANDLE, $this->addFetalHeartRateCard(...));
        $this->eventDispatcher->addListener(RestApiScopeEvent::EVENT_TYPE_GET_SUPPORTED_SCOPES, $this->addScopes(...));
    }

    /** system/DeviceAssociation.read, for the engine's backend-services client. */
    public function addScopes(RestApiScopeEvent $event): RestApiScopeEvent
    {
        if ($event->getApiType() === RestApiScopeEvent::API_TYPE_FHIR && $event->isSystemScopesEnabled()) {
            $scopes = $event->getScopes();
            if (!in_array(self::ASSOCIATION_SCOPE, $scopes, true)) {
                $scopes[] = self::ASSOCIATION_SCOPE;
                $event->setScopes($scopes);
            }
        }
        return $event;
    }

    /** Our templates, as "@sonic/...", in every Twig environment OpenEMR creates. */
    public function addTemplatePath(TwigEnvironmentEvent $event): void
    {
        $loader = $event->getTwigEnvironment()->getLoader();
        if ($loader instanceof FilesystemLoader && !in_array(self::TWIG_NAMESPACE, $loader->getNamespaces(), true)) {
            $loader->addPath(dirname(__DIR__) . '/templates', self::TWIG_NAMESPACE);
        }
    }

    /**
     * "Fetal Heart Rate" card at the top of the patient dashboard's main
     * column. No wearable linked: a field to link one by serial. Linked: the
     * latest value, the last 10 minutes, "Full trace" (public/trace.php, like
     * the Vitals card's "Trend") and "Unlink".
     */
    public function addFetalHeartRateCard(SectionEvent $event): SectionEvent
    {
        if ($event->getSection() !== 'primary') {
            return $event;
        }
        $globals = OEGlobalsBag::getInstance();
        // The session, not $globals: the dashboard switches patients (set_pid)
        // after the globals were loaded
        $pid = PatientSessionUtil::getPid();
        if ($pid <= 0) {
            return $event;
        }
        $assignment = AssignmentTable::current($pid);
        $session = SessionWrapperFactory::getInstance()->getActiveSession();
        $webroot = (string) $globals->get('webroot', '');
        $event->addCard(new CardModel([
            'title' => xl('Fetal Heart Rate'),
            'identifier' => self::CARD_ID,
            'acl' => ['patients', 'med'],
            'initiallyCollapsed' => false,
            'add' => false,
            'edit' => false,
            'collapse' => true,
            'templateFile' => '@' . self::TWIG_NAMESPACE . '/fhr_card.html.twig',
            'templateVariables' => [
                'auth' => false, // no add/edit buttons in the card header
                // The card's requests name their patient (src/PagePatient.php)
                'pid' => $pid,
                'linked' => $assignment !== null,
                'serial' => $assignment['serial'] ?? '',
                'since' => $assignment !== null ? date('Y-m-d H:i', intdiv((int) $assignment['start_ms'], 1000)) : '',
                'linkedBy' => $assignment['linked_by'] ?? '',
                'hasData' => TraceTable::hasData($pid, 'LOINC:55283-6'),
                'csrfToken' => CsrfUtils::collectCsrfToken($session, 'sonic'),
                'assignUrl' => $webroot . self::MODULE_PATH . '/public/assignment.php',
                'dataUrl' => $webroot . self::MODULE_PATH . '/public/trace_data.php',
                'pageUrl' => $webroot . self::MODULE_PATH . '/public/trace.php',
                'dygraphUrl' => $globals->get('assets_static_relative') . '/modified/dygraphs-2-0-0/dygraph.js',
            ],
        ]), 0);
        return $event;
    }

    public function wrapObservationCreate(RestApiCreateEvent $event): RestApiCreateEvent
    {
        // Our own route: wearable-to-patient associations, for the engine
        $associations = new DeviceAssociationController();
        $event->addToFHIRRouteMap(
            self::ASSOCIATION_ROUTE,
            fn(HttpRestRequest $request, OEGlobalsBag $globalsBag) => $associations->search($request)
        );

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

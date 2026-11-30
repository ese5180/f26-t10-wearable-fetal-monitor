<?php

/**
 * "Fetal Heart Rate" full trace, opened from the dashboard card's "Full trace"
 * button (templates/fhr_card.html.twig) as trace.php?pid=<pid>: that
 * patient's live fetal heart rate (even after another patient is opened in
 * the session), one value a second, from this module's trace table.
 * Drawn with dygraphs, the library OpenEMR's own vitals trends use; refreshes
 * every 5 seconds while "Live" is on.
 */

declare(strict_types=1);

require_once __DIR__ . '/../../../../globals.php';

use OpenEMR\Common\Acl\AccessDeniedHelper;
use OpenEMR\Common\Acl\AclMain;
use OpenEMR\Common\Database\QueryUtils;
use OpenEMR\Core\Header;
use OpenEMR\Modules\Sonic\PagePatient;

if (!AclMain::aclCheckCore('patients', 'med')) {
    AccessDeniedHelper::denyWithTemplate('ACL check failed for patients/med: Fetal Heart Rate', xl('Fetal Heart Rate'));
}

// Without a pid (an old link), the patient open in the session now
$patient = PagePatient::fromParam($_GET['pid'] ?? (string) ($pid ?? ''));
$name = '';
if ($patient > 0) {
    $row = QueryUtils::querySingleRow('SELECT fname, lname FROM patient_data WHERE pid = ?', [$patient]);
    $name = is_array($row) ? trim(($row['fname'] ?? '') . ' ' . ($row['lname'] ?? '')) : '';
}
?>
<!DOCTYPE html>
<html>
<head>
    <title><?php echo xlt('Fetal Heart Rate'); ?></title>
    <?php Header::setupHeader(['dygraphs']); ?>
    <style>
        #fhr-chart { width: 100%; height: 60vh; min-height: 280px; }
        .fhr-bar { display: flex; flex-wrap: wrap; gap: .5rem; align-items: center; margin: .5rem 0; }
        .fhr-now { font-size: 1.6rem; font-weight: 600; }
        .fhr-stale { color: #b45309; }
        .fhr-legend { font-size: .85rem; color: #555; }
        .fhr-sim { background: #d97706; color: #fff; font-weight: 600; font-size: .8rem;
                   padding: .1rem .45rem; border-radius: .25rem; letter-spacing: .03em; }
    </style>
</head>
<body class="body_top">
<div class="container-fluid">
    <h3><?php echo xlt('Fetal Heart Rate'); ?><?php echo $name !== '' ? ' &middot; ' . text($name) : ''; ?></h3>
    <?php if ($patient <= 0) { ?>
        <p><?php echo xlt('Select a patient first.'); ?></p>
    <?php } else { ?>
        <div class="fhr-bar">
            <span class="fhr-now" id="fhr-now">&ndash;</span>
            <span class="fhr-sim" id="fhr-sim" hidden><?php echo xlt('SIMULATED'); ?></span>
            <span id="fhr-status" class="text-muted"></span>
        </div>
        <div class="fhr-bar">
            <div class="btn-group btn-group-sm" role="group" id="fhr-windows">
                <button type="button" class="btn btn-secondary" data-min="10">10 min</button>
                <button type="button" class="btn btn-secondary active" data-min="30">30 min</button>
                <button type="button" class="btn btn-secondary" data-min="120">2 h</button>
                <button type="button" class="btn btn-secondary" data-min="720">12 h</button>
            </div>
            <label class="mb-0 ml-2"><input type="checkbox" id="fhr-live" checked> <?php echo xlt('Live'); ?></label>
        </div>
        <!-- Size inline: dygraphs only honours an inline size, and otherwise
             gives a chart built in a hidden tab its fixed 480x320 default -->
        <div id="fhr-chart" style="width: 100%; height: 60vh;"></div>
        <p class="fhr-legend">
            <?php echo xlt('One value a second from the wearable (LOINC 55283-6). Shaded: normal baseline 110-160 bpm. 0: no heart rate detected. Gaps: no data. Dashed orange: simulated by the wearable, not measured. Drag to zoom, double-click to reset; zooming turns Live off.'); ?>
        </p>
    <?php } ?>
</div>
<?php if ($patient > 0) { ?>
<script>
(function () {
    const DATA_URL = 'trace_data.php?pid=' + encodeURIComponent(<?php echo js_escape((string) $patient); ?>);
    const POLL_MS = 5000;
    // Between polls only newer points are fetched, but readings a wearable
    // buffered during a gap arrive later for earlier times: re-fetch the
    // whole window this often (less often for long windows, which are big)
    const FULL_MS_SHORT = 30000;   // windows up to an hour
    const FULL_MS_LONG = 300000;   // longer windows
    let lastFull = 0;
    const GAP_MS = 3000; // break the line where no value came for this long
    let windowMin = 30;
    let points = [];     // [t_ms, bpm, simulated 0/1], oldest first
    let graph = null;
    let timer = null;

    const live = document.getElementById('fhr-live');
    const nowEl = document.getElementById('fhr-now');
    const simEl = document.getElementById('fhr-sim');
    const statusEl = document.getElementById('fhr-status');

    // The page can be built in a hidden OpenEMR tab, where the chart can't
    // measure itself: redraw whenever its box changes size
    function followSize(box) {
        if (window.ResizeObserver) {
            new ResizeObserver(function () { if (graph) { graph.resize(); } }).observe(box);
        } else {
            window.addEventListener('resize', function () { if (graph) { graph.resize(); } });
        }
    }

    // Measured and simulated values as two series, so they never join up
    function rows() {
        const out = [];
        for (let i = 0; i < points.length; i++) {
            if (i > 0 && points[i][0] - points[i - 1][0] > GAP_MS) {
                out.push([new Date(points[i - 1][0] + 1), null, null]);
            }
            const sim = points[i][2] === 1;
            out.push([new Date(points[i][0]), sim ? null : points[i][1], sim ? points[i][1] : null]);
        }
        return out.length ? out : [[new Date(), null, null]];
    }

    function draw(now) {
        const opts = {
            file: rows(),
            dateWindow: live.checked ? [now - windowMin * 60000, now] : undefined,
        };
        if (graph === null) {
            graph = new Dygraph(document.getElementById('fhr-chart'), opts.file, {
                labels: ['Time', 'Fetal heart rate (bpm)', 'Simulated (bpm)'],
                ylabel: 'bpm',
                valueRange: [0, 210],
                series: {'Simulated (bpm)': {color: '#d97706', strokePattern: Dygraph.DASHED_LINE}},
                strokeWidth: 1.5,
                connectSeparatedPoints: false,
                legend: 'follow',
                dateWindow: opts.dateWindow,
                underlayCallback: function (ctx, area, g) {
                    const top = g.toDomYCoord(160), bottom = g.toDomYCoord(110);
                    ctx.fillStyle = 'rgba(16, 185, 129, 0.12)';
                    ctx.fillRect(area.x, top, area.w, bottom - top);
                },
                zoomCallback: function () { live.checked = false; },
            });
            followSize(document.getElementById('fhr-chart'));
        } else {
            graph.updateOptions(opts);
        }
        const last = points[points.length - 1];
        if (last) {
            const age = Math.round((now - last[0]) / 1000);
            nowEl.textContent = Math.round(last[1]) + ' bpm';
            simEl.hidden = last[2] !== 1;
            statusEl.textContent = age <= 30 ? 'Updated ' + age + ' s ago'
                : 'No signal for ' + (age < 120 ? age + ' s' : Math.round(age / 60) + ' min');
            statusEl.className = age <= 30 ? 'text-muted' : 'fhr-stale';
        } else {
            nowEl.textContent = '–';
            simEl.hidden = true;
            statusEl.textContent = 'No readings in this window';
        }
    }

    async function load(full) {
        const now = Date.now();
        if (now - lastFull >= (windowMin <= 60 ? FULL_MS_SHORT : FULL_MS_LONG)) {
            full = true;
        }
        if (full) {
            lastFull = now;
        }
        const from = full || points.length === 0 ? now - windowMin * 60000 : points[points.length - 1][0] + 1;
        try {
            const r = await fetch(DATA_URL + '&from=' + from, {credentials: 'same-origin'});
            if (!r.ok) { throw new Error('HTTP ' + r.status); }
            const body = await r.json();
            points = full ? body.points : points.concat(body.points);
            const cutoff = body.now - windowMin * 60000;
            while (points.length && points[0][0] < cutoff) { points.shift(); }
            draw(body.now);
        } catch (e) {
            statusEl.textContent = 'Could not load readings (' + e.message + ')';
            statusEl.className = 'fhr-stale';
        }
    }

    document.getElementById('fhr-windows').addEventListener('click', function (ev) {
        const btn = ev.target.closest('button[data-min]');
        if (!btn) { return; }
        this.querySelectorAll('button').forEach(b => b.classList.toggle('active', b === btn));
        windowMin = parseInt(btn.dataset.min, 10);
        live.checked = true;
        load(true);
    });
    live.addEventListener('change', function () { if (live.checked) { load(true); } });

    load(true);
    timer = setInterval(function () { if (live.checked) { load(false); } }, POLL_MS);
})();
</script>
<?php } ?>
</body>
</html>

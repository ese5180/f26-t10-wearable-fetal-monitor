// Hover for static SVG line charts (<figure class="line-chart">): a crosshair snaps to the
// nearest x position and a tooltip shows that point's value.
document.querySelectorAll('figure.line-chart').forEach(function (fig) {
  var svg = fig.querySelector('svg');
  var hit = svg.querySelector('.hit');
  var cross = svg.querySelector('.crosshair');
  var tip = fig.querySelector('.chart-tooltip');
  var points = Array.prototype.slice.call(svg.querySelectorAll('.point'));
  if (!hit || !points.length) return;

  function toSvgX(clientX) {
    var pt = svg.createSVGPoint();
    pt.x = clientX; pt.y = 0;
    return pt.matrixTransform(svg.getScreenCTM().inverse()).x;
  }

  function show(e) {
    var x = toSvgX(e.clientX);
    var best = points[0];
    points.forEach(function (p) {
      if (Math.abs(p.cx.baseVal.value - x) < Math.abs(best.cx.baseVal.value - x)) best = p;
    });
    points.forEach(function (p) { p.classList.toggle('active', p === best); });
    var cx = best.cx.baseVal.value;
    cross.setAttribute('x1', cx); cross.setAttribute('x2', cx);
    cross.style.visibility = 'visible';

    tip.textContent = best.dataset.x + ' m: ' + best.dataset.y + ' dBm';
    tip.hidden = false;
    var box = best.getBoundingClientRect(), figBox = fig.getBoundingClientRect();
    var left = box.left + box.width / 2 - figBox.left;
    tip.style.left = Math.min(Math.max(left, tip.offsetWidth / 2), fig.clientWidth - tip.offsetWidth / 2) + 'px';
    tip.style.top = (box.top - figBox.top - 8) + 'px';
  }

  function hide() {
    tip.hidden = true;
    cross.style.visibility = 'hidden';
    points.forEach(function (p) { p.classList.remove('active'); });
  }

  hit.addEventListener('pointermove', show);
  hit.addEventListener('pointerdown', show);
  hit.addEventListener('pointerleave', hide);
  hide();
});

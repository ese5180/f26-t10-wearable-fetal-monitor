// Highlight the table-of-contents entry for the section currently on screen.
(function () {
  // Each contents link paired with the heading it points to
  var items = Array.prototype.slice.call(document.querySelectorAll('#markdown-toc a'))
    .map(function (a) {
      return { link: a, el: document.getElementById(decodeURIComponent(a.hash.slice(1))) };
    })
    .filter(function (it) { return it.el; });
  if (!items.length) return;

  // A section becomes active once its heading reaches this many px from the top of the
  // window. Clicking an entry parks the heading 1.5rem (24px) from the top (scroll-margin-top
  // in main.scss), so this must be a little more than that or the click and highlight disagree.
  function activationLine() { return 40; }

  // Short sections at the end of the page can never scroll up to the activation line.
  // Those sections (plus the one before them) share the last stretch of scrolling
  // equally, so each gets its turn and only the very bottom highlights the last one.
  function geometry() {
    var line = activationLine();
    var maxScroll = document.documentElement.scrollHeight - window.innerHeight;
    var tops = items.map(function (it) { return it.el.getBoundingClientRect().top + window.scrollY; });
    var first = -1; // first section that can't reach the line
    for (var i = 0; i < tops.length; i++) {
      if (tops[i] - line > maxScroll) { first = i; break; }
    }
    var g = { tops: tops, line: line, maxScroll: maxScroll, zoneStart: -1 };
    if (first !== -1) {
      g.zoneStart = Math.max(first - 1, 0);
      g.base = Math.max(0, Math.min(tops[g.zoneStart] - line, maxScroll));
      g.count = tops.length - g.zoneStart;
    }
    return g;
  }

  function activeIndex(g, y) {
    if (g.zoneStart !== -1 && y >= g.base) {
      var span = g.maxScroll - g.base;
      if (span <= 0) return g.tops.length - 1;
      return g.zoneStart + Math.min(g.count - 1, Math.floor((y - g.base) / span * g.count));
    }
    var idx = 0;
    for (var i = 0; i < g.tops.length; i++) {
      if (g.tops[i] - g.line <= y) idx = i;
    }
    return idx;
  }

  // Scroll position that makes section i the active one
  function scrollTargetFor(g, i) {
    if (g.zoneStart === -1 || i < g.zoneStart) return null; // normal anchor jump is fine
    if (i === g.tops.length - 1) return g.maxScroll;
    var span = g.maxScroll - g.base;
    return g.base + (i - g.zoneStart + 0.5) / g.count * span;
  }

  function update() {
    var idx = activeIndex(geometry(), window.scrollY);
    items.forEach(function (it, i) { it.link.classList.toggle('active', i === idx); });
  }

  function jumpTo(i, smooth) {
    var y = scrollTargetFor(geometry(), i);
    if (y === null) return false;
    window.scrollTo({ top: y, behavior: smooth ? 'smooth' : 'auto' });
    return true;
  }

  items.forEach(function (it, i) {
    it.link.addEventListener('click', function (e) {
      if (jumpTo(i, true)) {
        e.preventDefault();
        history.pushState(null, '', it.link.hash);
      }
    });
  });

  var ticking = false;
  window.addEventListener('scroll', function () {
    if (!ticking) {
      ticking = true;
      requestAnimationFrame(function () { update(); ticking = false; });
    }
  }, { passive: true });
  window.addEventListener('resize', update);

  // Opening the page at #section (or a link from another page) lands on the matching spot
  window.addEventListener('load', function () {
    var id = decodeURIComponent(location.hash.slice(1));
    for (var i = 0; i < items.length; i++) {
      if (items[i].el.id === id) { jumpTo(i, false); break; }
    }
    update();
  });
  update();

  // Show the project title in the sidebar once the page's own title has scrolled away
  var nav = document.querySelector('.toc');
  var title = document.querySelector('.report h1');
  if (nav && title && 'IntersectionObserver' in window) {
    var copy = document.createElement('a');
    copy.className = 'toc-site-title';
    copy.href = '#' + title.id;
    copy.textContent = title.textContent;
    nav.insertBefore(copy, nav.firstChild);
    new IntersectionObserver(function (entries) {
      nav.classList.toggle('show-title', !entries[0].isIntersecting);
    }).observe(title);
  }
})();

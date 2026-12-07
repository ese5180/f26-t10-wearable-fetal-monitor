// Highlight the table-of-contents entry for the section currently on screen.
(function () {
  var links = Array.prototype.slice.call(document.querySelectorAll('#markdown-toc a'));
  var targets = links
    .map(function (a) { return document.getElementById(decodeURIComponent(a.hash.slice(1))); })
    .filter(Boolean);
  if (!targets.length) return;

  function update() {
    var offset = window.innerHeight * 0.25;
    var current = targets[0];
    for (var i = 0; i < targets.length; i++) {
      if (targets[i].getBoundingClientRect().top <= offset) current = targets[i];
    }
    // At the very bottom, the last sections can't scroll high enough: pick the last one
    if (window.innerHeight + window.scrollY >= document.documentElement.scrollHeight - 2) {
      current = targets[targets.length - 1];
    }
    links.forEach(function (a) {
      a.classList.toggle('active', a.hash.slice(1) === current.id);
    });
  }

  var ticking = false;
  window.addEventListener('scroll', function () {
    if (!ticking) {
      ticking = true;
      requestAnimationFrame(function () { update(); ticking = false; });
    }
  }, { passive: true });
  window.addEventListener('resize', update);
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

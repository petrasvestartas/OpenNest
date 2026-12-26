/* Loads the figures of the solver pages on the pages that have some. */
(function () {
  'use strict';
  var base = new URL('.', document.currentScript.src).href, mark = new URL(document.currentScript.src).search, loaded = {};
  function load(name) {
    return loaded[name] = loaded[name] || new Promise(function (resolve, reject) {
      var s = document.createElement('script'); s.src = base + name + mark; s.onload = resolve; s.onerror = reject; document.head.append(s);
    });
  }
  function scan() {
    if (!document.querySelector('.sf[data-sf]')) return;
    var first = window.OpenNestLive ? Promise.resolve() : load('opennest_live.js');
    first.then(function () { return load('solver_figures.js'); }).then(function () { return load('solver_figures_3d.js'); })
      .then(function () { window.OpenNestFigures.scan(); }, function () {});
  }
  if (window.document$ && window.document$.subscribe) window.document$.subscribe(scan);
  else if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', scan); else scan();
})();

/* The real OpenNest solvers inside the page. The engines are compiled to WebAssembly (tools/web/wasm.sh) and load only
   when something is nested. Everything runs on the reader's computer, in a web worker with one thread.

   var run = OpenNestLive.nest({
     solver: 'OpenNest2',             // or 'OpenNest1', 'OpenNestCollision', 'OpenNestConstructive'
     parts:  [{ outline: [[0, 0], [40, 0], [40, 20], [0, 20]], holes: [], copies: 3, rotations: 0 }],
     sheets: [{ width: 200, height: 100, copies: 2 }],      // or { outline: [...], holes: [...], copies: 1 }
     options: { spacing: 2, rotations: 4, seed: 30, inputOrder: true },
     seconds: 5,                      // the solver finishes with what it has; for Constructive it is the working time
     onProgress: function (info) {}   // info.kind: 'candidate', 'round' or 'best', with info.placements
   });
   run.then(function (result) { result.placements ... }, function (error) {});
   run.stop();                        // ends it now; the promise gives the last layout with stopped: true

   A placement is { part, copy, sheet, x, y, angle, mirrored }. sheet is -1 for a part that was not placed. Turn the
   part's own points by `angle` degrees around (0, 0) - if mirrored, first x -> -x - then move them by x, y. The result is
   in the coordinates of its sheet; OpenNestLive.place(points, placement) does it.
   Options, with the names of the components in brackets and their defaults:
     all          spacing 0 (twice the Offset of Geometry), edge (distance to the sheet edge; spacing / 2, OpenNest1: spacing),
                  rotations, seed, elementHoles true
     OpenNest2    generations 10 [Iterations], placement 'gravity' | 'box' | 'squeeze' | 'bottom left' [Packing],
     OpenNest1    allRotations, mutation 10, population 10, inputOrder false
     Collision    iterations 4000, poles 48, compact 1, fit 0
     Constructive extraAngles true, layoutSearch true, mirror false
   With `trace: true` every step is reported, not only as many as an eye can follow. */
(function () {
  'use strict';
  if (window.OpenNestLive) return;
  var base = new URL('.', document.currentScript.src).href, mark = new URL(document.currentScript.src).search, idle = [];

  function supported() { return typeof Worker === 'function' && typeof WebAssembly === 'object'; }

  // One worker per running job; finished ones wait for the next, with their engine loaded.
  function start(job, onProgress) {
    var worker = null, finished = false, last = null, stop;
    var promise = new Promise(function (resolve, reject) {
      if (!supported()) { reject(new Error('This browser cannot run the solver.')); return; }
      worker = idle.pop() || new Worker(base + 'opennest_worker.js' + mark);
      var end = function (keep) { finished = true; worker.onmessage = worker.onerror = null; if (keep && idle.length < 3) idle.push(worker); else worker.terminate(); };
      stop = function () {
        if (finished) return;
        end(false);
        var list = last ? last.placements : [], placed = list.filter(function (p) { return p.sheet >= 0; });
        var sheets = {}; placed.forEach(function (p) { sheets[p.sheet] = 1; });
        resolve({ solver: job.solver, placements: list, placed: placed.length, sheets: Object.keys(sheets).length, stopped: true,
                  finished: !!last && last.kind !== 'round', milliseconds: last ? last.milliseconds : 0,
                  requested: (job.parts || []).reduce(function (n, p) { return n + (p.copies === undefined ? 1 : p.copies); }, 0) });
      };
      worker.onmessage = function (event) {
        var m = event.data;
        if (m.progress) {
          // For a stop: the best layout, not the last one tried.
          if (m.progress.placements && (m.progress.kind !== 'candidate' || m.progress.better)) last = m.progress;
          if (onProgress) onProgress(m.progress);
        } else if (m.result) { end(true); resolve(m.result); }
        else if (m.error) { end(false); reject(new Error(m.error)); }
      };
      worker.onerror = function (event) { event.preventDefault(); end(false); reject(new Error('The solver could not be loaded.')); };
      worker.postMessage({ job: job, base: base + 'wasm/' });
    });
    promise.stop = function () { stop && stop(); };
    return promise;
  }

  function copyOf(job, task) {
    var c = {}, k;
    for (k in job) if (typeof job[k] !== 'function') c[k] = job[k];
    if (task) c.task = task;
    return c;
  }

  window.OpenNestLive = {
    supported: supported,
    nest: function (job) { var c = copyOf(job); c.solver = c.solver || 'OpenNest2'; return start(c, job.onProgress); },
    // { parts: [{ vertices, faces, copies }], container: [x, y, z], options: { resolution, orientations, clearance } }
    nest3d: function (job) { return start(copyOf(job, 'solve3d')); },
    // { placed: [rings], part: ring, width, height } -> { noFit: [loops per part], allowed: loops, inner: loops }
    regions: function (job) { return start(copyOf(job, 'regions')); },
    place: function (points, p) {
      var a = p.angle * Math.PI / 180, c = Math.cos(a), s = Math.sin(a), f = p.mirrored ? -1 : 1;
      return points.map(function (q) { return [c * f * q[0] - s * q[1] + p.x, s * f * q[0] + c * q[1] + p.y]; });
    }
  };
})();

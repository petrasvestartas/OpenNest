/* Runs one engine of OpenNest, compiled to WebAssembly by tools/web/build.sh, in a web worker.
   Used through opennest_live.js; tools/web/check.mjs loads the same file in Node. */
(function (scope) {
  'use strict';
  var ENGINE = { OpenNest2: 'nfp', OpenNest1: 'nfp', OpenNestCollision: 'collision', OpenNestConstructive: 'constructive' };
  var PLACEMENT = { box: 0, gravity: 1, squeeze: 2, bottomleft: 3 };
  var KIND = { 1: 'candidate', 2: 'round', 3: 'best' };

  function value(options, name, standard) { return options && options[name] !== undefined && options[name] !== null ? options[name] : standard; }
  function flag(options, name, standard) { return value(options, name, standard) ? 1 : 0; }

  // Copies plain arrays into the memory of the engine and frees them together.
  function Memory(M) {
    var held = [];
    function put(list, bytes, view) {
      var at = M._malloc(Math.max(8, list.length * bytes));
      held.push(at);
      if (list.length) M[view].set(list, at / bytes);
      return at;
    }
    return {
      ints: function (list) { return put(list, 4, 'HEAP32'); },
      doubles: function (list) { return put(list, 8, 'HEAPF64'); },
      free: function () { held.forEach(function (at) { M._free(at); }); held = []; }
    };
  }

  function flat(ring) { var out = []; ring.forEach(function (p) { out.push(p[0], p[1]); }); return out; }
  function open(ring) {
    var a = ring[0], b = ring[ring.length - 1];
    return ring.length > 3 && a[0] === b[0] && a[1] === b[1] ? ring.slice(0, -1) : ring;
  }
  function box(ring) {
    var b = [Infinity, Infinity, -Infinity, -Infinity];
    ring.forEach(function (p) { b = [Math.min(b[0], p[0]), Math.min(b[1], p[1]), Math.max(b[2], p[0]), Math.max(b[3], p[1])]; });
    return b;
  }

  // The Offset input of the Geometry component: outline grown, holes shrunk, corners rounded.
  function offsetRing(M, ring, distance, shrink) {
    if (!(distance > 0)) return ring;
    var memory = Memory(M), out = memory.doubles(new Float64Array(8192));
    var sagitta = Math.min(Math.max(0.004 * distance, 0.01), 0.05);
    var n = M._on_offset_ring(ring.length, memory.doubles(flat(ring)), distance, shrink ? 1 : 0, sagitta, 4096, out), result = null;
    if (n > 2) { result = []; for (var i = 0; i < n; i++) result.push([M.HEAPF64[out / 8 + 2 * i], M.HEAPF64[out / 8 + 2 * i + 1]]); }
    memory.free();
    return result;
  }

  function sheetRings(sheet) {
    if (sheet.outline) return [open(sheet.outline)].concat((sheet.holes || []).map(open));
    var w = sheet.width, h = sheet.height;
    return [[[0, 0], [w, 0], [w, h], [0, h]]].concat((sheet.holes || []).map(open));
  }

  // M: the loaded engine. send(kind, message): called while it runs. Returns the result.
  function solve(M, job, send) {
    var options = job.options || {}, solver = job.solver || 'OpenNest2', one = solver === 'OpenNest1';
    var spacing = Math.max(0, value(options, 'spacing', 0)), grow = spacing / 2;
    var edge = Math.max(0, value(options, 'edge', one ? spacing : grow) - grow);
    var memory = Memory(M), handle = M._on_nest_create(), started = performance.now();
    var sheets = [], widest = 0, first = [], firsts = [], offsets = [0], total = 0, lastPicture = -1e9, small = false;
    var message = function () { return M.UTF8ToString(M._on_nest_error(handle)); };
    try {
      job.sheets.forEach(function (sheet) {
        var rings = sheetRings(sheet), b = box(rings[0]);
        if (edge > 0) {
          rings = rings.map(function (r, i) { return offsetRing(M, r, edge, i === 0); }).filter(Boolean);
        }
        widest = Math.max(widest, b[2] - b[0]);
        for (var c = 0; c < Math.max(1, value(sheet, 'copies', 1)); c++) sheets.push({ rings: rings, corner: [b[0], b[1]] });
      });
      var pitch = 2 * widest;
      function add(call, rings, dx, dy, rest) {
        var sizes = [], xyz = [];
        rings.forEach(function (r) {
          sizes.push(r.length + 1);
          r.concat([r[0]]).forEach(function (p) { xyz.push(p[0] + dx, p[1] + dy, 0); });
        });
        if (M[call].apply(null, [handle, 0].concat([rings.length, memory.ints(sizes), memory.doubles(xyz)], rest)) < 0)
          throw new Error(message() || 'The solver refused an outline.');
      }
      sheets.forEach(function (s, i) { add('_on_nest_add_sheet', s.rings, i * pitch - s.corner[0], -s.corner[1], []); });
      job.parts.forEach(function (part, i) {
        var rings = [offsetRing(M, open(part.outline), grow, false)];
        (part.holes || []).forEach(function (h) { var r = offsetRing(M, open(h), grow, true); if (r) rings.push(r); });
        if (!rings[0]) throw new Error('A part has no usable outline.');
        var copies = Math.max(1, value(part, 'copies', 1));
        first.push(rings[0][0]);
        firsts.push(rings[0][0][0], rings[0][0][1]);
        total += copies; offsets.push(total);
        add('_on_nest_add_group', rings, 0, 0, [copies, Math.max(0, value(part, 'rotations', 0)), i]);
      });
      M._web_setup(solver === 'OpenNestConstructive' ? 0 : Math.max(0, value(job, 'seconds', 0)), pitch, first.length, memory.doubles(firsts));

      // Rows of the engine to one entry per placed copy. strip: on the endless strip of the collision solver.
      var read = function (rows, strip) {
        var list = [], counter = {};
        for (var r = 0; r < rows.length; r += 9) {
          var part = rows[r], sheet = rows[r + 2], m = [rows[r + 3], rows[r + 4], rows[r + 5], rows[r + 6]], x = rows[r + 7], y = rows[r + 8];
          var number = rows[r + 1];
          if (part < 0) {                                  // collision: numbered through, first point at the origin
            part = 0; while (offsets[part + 1] <= number) part++;
            number -= offsets[part];
            x -= m[0] * first[part][0] + m[1] * first[part][1];
            y -= m[2] * first[part][0] + m[3] * first[part][1];
          } else { counter[part] = (counter[part] || 0) + 1; number = counter[part] - 1; if (sheet >= 0 && !strip) x -= sheet * pitch; }
          var corner = sheet >= 0 && sheets[sheet] ? sheets[sheet].corner : [0, 0];
          list.push({ part: part, copy: number, sheet: sheet, x: x + corner[0], y: y + corner[1],
                      angle: Math.atan2(m[2], m[3]) * 180 / Math.PI, mirrored: m[0] * m[3] - m[1] * m[2] < 0 });
        }
        return list;
      };
      M.onSend = function (kind, rows, a, b, c, d) {
        var now = performance.now(), info = { kind: KIND[kind], milliseconds: now - started };
        if (kind === 1) {
          if (!job.trace && !d && now - lastPicture < 60) return;
          info.fitness = a; info.generation = b; info.index = c; info.better = !!d;
          info.placements = read(rows, true);
        } else if (kind === 2) {
          info.overlap = a; info.width = b; info.round = c; info.sheetWidth = d;
          if (rows.length) info.placements = read(rows, true);
          else if (!job.trace) return;
        } else {
          info.placements = read(rows, false);
        }
        lastPicture = now;
        send(info);
      };

      var code, settings;
      if (ENGINE[solver] === 'nfp') {
        settings = [value(options, 'rotations', 4), typeof options.placement === 'number' ? options.placement : value(PLACEMENT, String(value(options, 'placement', 'gravity')).toLowerCase().replace(/[^a-z]/g, ''), 1),
          value(options, 'seed', one ? 1 : 30), value(options, 'mutation', 10), value(options, 'population', 10),
          value(options, 'generations', one ? 6 : 10), value(options, 'attempts', 1), flag(options, 'allRotations', !one),
          1, flag(options, 'elementHoles', true), flag(options, 'inputOrder', false),
          0, value(options, 'tolerance', one ? 0.1 : 0)];
        code = M._web_solve_nfp(handle, memory.doubles(settings));
      } else if (solver === 'OpenNestCollision') {
        settings = [value(options, 'rotations', 3600), value(options, 'seed', 100), value(options, 'iterations', 4000),
          value(options, 'elementHoles', 1) === true ? 1 : +value(options, 'elementHoles', 1), value(options, 'poles', 48), value(options, 'compact', 1),
          value(options, 'fit', 0), 1, job.trace ? 0 : 40];
        code = M._web_solve_collision(handle, memory.doubles(settings));
      } else if (solver === 'OpenNestConstructive') {
        settings = [value(job, 'seconds', 10), value(options, 'rotations', 8), value(options, 'seed', 100), flag(options, 'elementHoles', true),
          flag(options, 'mirror', false), flag(options, 'extraAngles', true), flag(options, 'layoutSearch', true)];
        code = M._web_solve_constructive(handle, memory.doubles(settings));
        if (code === -2) throw new Error(M.UTF8ToString(M._nc_last_error()));
      } else throw new Error('Unknown solver: ' + solver);
      if (code < 0) throw new Error(message() || 'The solver stopped with an error.');
      var time = performance.now() - started;

      var groups = memory.ints(new Int32Array(total)), sheetOf = memory.ints(new Int32Array(total)), at = memory.doubles(new Float64Array(7 * total));
      var n = M._on_nest_result(handle, total, groups, sheetOf, at), rows = [];
      for (var i = 0; i < n; i++) {
        var q = at / 8 + 7 * i, m = M.HEAPF64, g = M.HEAP32[groups / 4 + i], s = M.HEAP32[sheetOf / 4 + i];
        var px = m[q] * first[g][0] + m[q + 1] * first[g][1] + m[q + 4];
        rows.push(g, i, s < 0 ? -1 : Math.floor(px / pitch + 0.1), m[q], m[q + 1], m[q + 2], m[q + 3], m[q + 4], m[q + 5]);
      }
      var list = read(rows, false), used = {}, placed = 0;
      list.forEach(function (p) { if (p.sheet >= 0) { used[p.sheet] = 1; placed++; } });
      return { solver: solver, placements: list, placed: placed, requested: total, sheets: Object.keys(used).length, milliseconds: time };
    } finally {
      M.onSend = null;
      memory.free();
      M._on_nest_destroy(handle);
    }
  }

  // The regions around placed parts (web_regions in tools/web/nfp_web.cpp).
  function regions(M, job) {
    var memory = Memory(M);
    var at = M._web_regions(job.placed.length, memory.ints(job.placed.map(function (r) { return r.length; })),
      memory.doubles([].concat.apply([], job.placed.map(flat))), job.part.length, memory.doubles(flat(job.part)), job.width, job.height) / 8;
    var list = function () {
      var loops = [];
      for (var k = M.HEAPF64[at++]; k > 0; k--) {
        var ring = [];
        for (var n = M.HEAPF64[at++]; n > 0; n--) { ring.push([M.HEAPF64[at], M.HEAPF64[at + 1]]); at += 2; }
        loops.push(ring);
      }
      return loops;
    };
    var result = { noFit: job.placed.map(list), allowed: null, inner: null };
    result.allowed = list(); result.inner = list();
    memory.free();
    return result;
  }

  // Rows of numbers behind a count (web_circles, web_positions).
  function table(M, at, width) {
    var rows = [], n = M.HEAPF64[at / 8];
    for (var i = 0; i < n; i++) rows.push(Array.from(M.HEAPF64.subarray(at / 8 + 1 + i * width, at / 8 + 1 + (i + 1) * width)));
    return rows;
  }
  function circles(M, job) {
    var memory = Memory(M), rows = table(M, M._web_circles(job.part.length, memory.doubles(flat(job.part))), 3);
    memory.free();
    return rows;
  }
  // job.placed: [[part, angle, x, y]], job.next: number of the part to place. -> [[angle, x, y, x0, y0, x1, y1]]
  function positions(M, job) {
    var memory = Memory(M), at = M._web_positions(job.parts.length, memory.ints(job.parts.map(function (r) { return r.length; })),
      memory.doubles([].concat.apply([], job.parts.map(flat))), job.angles, job.placed.length, memory.doubles([].concat.apply([], job.placed)),
      job.next, job.corner || 0, job.limit || 1, job.width, job.height);
    var rows = table(M, at, 7);
    memory.free();
    return rows;
  }

  // Parts as closed triangle meshes: vertices [[x, y, z]], faces [[a, b, c]]. container: [x, y, z].
  function solve3d(M, job) {
    var memory = Memory(M), o = job.options || {}, started = performance.now(), copies = job.parts.map(function (p) { return value(p, 'copies', 1); });
    var n = copies.reduce(function (a, b) { return a + b; }, 0), all = function (key) { return [].concat.apply([], [].concat.apply([], job.parts.map(function (p) { return p[key]; }))); };
    var params = M._malloc(40), i32 = params / 4, f64 = params / 8;
    M.HEAP32[i32] = value(o, 'resolution', 64); M.HEAP32[i32 + 1] = value(o, 'orientations', 24);
    M.HEAPF64[f64 + 1] = value(o, 'heightPenalty', 1e8); M.HEAP32[i32 + 4] = flag(o, 'largestFirst', true); M.HEAP32[i32 + 5] = 1;
    M.HEAPF64[f64 + 3] = value(o, 'clearance', 0);
    var t = [0, 1, 2].map(function () { return memory.doubles(new Float64Array(n)); }), rot = memory.doubles(new Float64Array(9 * n));
    var id = memory.ints(new Int32Array(n)), part = memory.ints(new Int32Array(n)), used = memory.ints([0]);
    var placed = M._nest_spectral(job.parts.length, memory.ints(job.parts.map(function (p) { return p.vertices.length; })), memory.doubles(all('vertices')),
      memory.ints(job.parts.map(function (p) { return p.faces.length; })), memory.ints(all('faces')), memory.ints(copies),
      job.container[0], job.container[1], job.container[2], params, t[0], t[1], t[2], rot, id, part, used, 0);
    var list = [];
    for (var i = 0; i < n; i++) list.push({ part: M.HEAP32[part / 4 + i], placed: M.HEAP32[id / 4 + i] === 0,
      move: t.map(function (a) { return M.HEAPF64[a / 8 + i]; }), rotation: Array.from(M.HEAPF64.subarray(rot / 8 + 9 * i, rot / 8 + 9 * i + 9)) });
    memory.free(); M._free(params);
    if (placed < 0) throw new Error('The solver refused the input (' + placed + ').');
    return { solver: 'OpenNest3D', placements: list, placed: placed, requested: n, milliseconds: performance.now() - started };
  }

  var TASKS = { solve3d: ['3d', solve3d], regions: ['nfp', regions], circles: ['collision', circles], positions: ['constructive', positions] };
  function engineOf(job) { return job.task ? (TASKS[job.task] || [])[0] : ENGINE[job.solver || 'OpenNest2']; }
  function run(M, job, send) { return job.task ? TASKS[job.task][1](M, job) : solve(M, job, send); }

  if (typeof importScripts === 'function') {
    var loaded = {};
    scope.onmessage = function (event) {
      var job = event.data.job, base = event.data.base, engine = engineOf(job);
      if (!engine) { scope.postMessage({ error: 'Unknown solver: ' + job.solver }); return; }
      if (!loaded[engine]) {
        importScripts(base + 'opennest_' + engine + '.js');
        loaded[engine] = scope['OpenNestWasm_' + engine]({ locateFile: function (name) { return base + name; } });
      }
      loaded[engine].then(function (M) {
        scope.postMessage({ ready: true });
        scope.postMessage({ result: run(M, job, function (info) { scope.postMessage({ progress: info }); }) });
      }).catch(function (e) { loaded[engine] = null; scope.postMessage({ error: String(e && e.message || e) }); });
    };
  } else scope.OpenNestRun = { run: run, engineOf: engineOf };
})(typeof self !== 'undefined' ? self : globalThis);

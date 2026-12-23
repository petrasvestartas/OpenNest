/* The two figures of the OpenNest3D page: voxels in the plane (a drawing of the idea) and the real solver in a box. */
(function () {
  'use strict';
  var F = window.OpenNestFigures; if (!F) return;
  var T = F.tools, el = T.el;

  // ---- voxels, in the plane --------------------------------------------------------------------------------------------
  F.add('voxels', function (figure) {
    var W = 30, H = 16, f = T.frame(figure), turned = 0, next = 0, point = null, tray, root, placed = [];
    var PARTS = [
      ['XXXXXXX', 'XXXXXXX', 'XX.....', 'XX.....', 'XX.....'], ['XXXXXX', 'XXXXX.', 'XXXX..', 'XXX...', 'XX....'],
      ['XXX...XXX', 'XXX...XXX', 'XXXXXXXXX'], ['XXXX', 'XXXX', 'XXXX', 'XXXX'], ['XXXXXXXXXX', 'XXXXXXXXXX'], ['XXXXX', 'XXXXX', 'XX...', 'XX...']];
    function cells(n, turns) {
      var c = []; PARTS[n].forEach(function (row, j) { row.split('').forEach(function (v, i) { if (v === 'X') c.push([i, j]); }); });
      for (var k = 0; k < turns; k++) c = c.map(function (q) { return [-q[1], q[0]]; });
      var x = Math.min.apply(null, c.map(function (q) { return q[0]; })), y = Math.min.apply(null, c.map(function (q) { return q[1]; }));
      return c.map(function (q) { return [q[0] - x, q[1] - y]; });
    }
    function reset() { tray = []; for (var i = 0; i < W * H; i++) tray.push(0); placed = []; next = 0; [0, 3].forEach(function () { put(best()); }); point = null; paint(); }
    // Steps from every cell to the nearest full one.
    function distance() {
      var d = tray.map(function (v) { return v ? 0 : 99; }), i, j;
      for (i = 0; i < W; i++) for (j = 0; j < H; j++) { if (i) d[j * W + i] = Math.min(d[j * W + i], d[j * W + i - 1] + 1); if (j) d[j * W + i] = Math.min(d[j * W + i], d[(j - 1) * W + i] + 1); }
      for (i = W - 1; i >= 0; i--) for (j = H - 1; j >= 0; j--) { if (i < W - 1) d[j * W + i] = Math.min(d[j * W + i], d[j * W + i + 1] + 1); if (j < H - 1) d[j * W + i] = Math.min(d[j * W + i], d[(j + 1) * W + i] + 1); }
      return d;
    }
    // For every position: how many cells would be used twice, and the score.
    function map(turns) {
      var c = cells(next, turns), w = 1 + Math.max.apply(null, c.map(function (q) { return q[0]; })), h = 1 + Math.max.apply(null, c.map(function (q) { return q[1]; })), d = distance(), list = [];
      for (var y = 0; y <= H - h; y++) for (var x = 0; x <= W - w; x++) {
        var twice = 0, far = 0;
        c.forEach(function (q) { var k = (y + q[1]) * W + x + q[0]; if (tray[k]) twice++; far += d[k]; });
        list.push({ x: x, y: y, twice: twice, score: far + 1e4 * Math.pow(y / H, 3), turns: turns });
      }
      return list;
    }
    function lowest(list) { return list.reduce(function (b, q) { return !q.twice && (!b || q.score < b.score) ? q : b; }, null); }
    function best() { return lowest([0, 1, 2, 3].reduce(function (l, t) { return l.concat(map(t)); }, [])); }
    function put(q) {
      if (!q) return false;
      placed.push(cells(next, q.turns).map(function (c) { tray[(q.y + c[1]) * W + q.x + c[0]] = 1; return [c[0] + q.x, c[1] + q.y]; }));
      next = (next + 1) % PARTS.length; turned = 0; return true;
    }
    function blocks(list, c) { return '<g class="' + c + '">' + list.map(function (q) { return '<rect x="' + (q[0] + 0.04) + '" y="' + (q[1] + 0.04) + '" width=".92" height=".92"/>'; }).join('') + '</g>'; }
    function paint() {
      var list = map(turned), free = list.filter(function (q) { return !q.twice; }), win = lowest(list), show = point || win, c = cells(next, turned);
      var inner = T.rect(0, 0, W, H, 'sf-sheet') + placed.map(function (p) { return blocks(p, 'sf-vox'); }).join('');
      if (show) {
        inner += blocks(c.map(function (q) { return [q[0] + show.x, q[1] + show.y]; }), 'sf-vox-next');
        inner += blocks(c.map(function (q) { return [q[0] + show.x, q[1] + show.y]; }).filter(function (q) { return tray[q[1] * W + q[0]]; }), 'sf-vox-bad');
      }
      inner += free.map(function (q) { return '<circle cx="' + (q.x + 0.5) + '" cy="' + (q.y + 0.5) + '" r="' + (q === win ? 0.42 : 0.16) + '" class="' + (q === win ? 'sf-dot' : 'sf-hit') + '"/>'; }).join('');
      root = T.draw(f.stage.firstElementChild, T.svg(0, 0, W, H, inner, 'A box of ' + W + ' by ' + H + ' cells with parts and the free positions of the next part'));
      if (!show) f.say('No free position is left at this angle.');
      else if (point && point.twice) f.say('<b>' + point.twice + ' cells would be used twice.</b> This position is not possible.');
      else if (point) f.say('No cell is used twice. Score <b>' + Math.round(point.score) + '</b>, the best position has <b>' + Math.round(win.score) + '</b>. Lower wins.');
      else f.say('Each pink dot is a position of the lower left cell of the part at which no cell is used twice. The large dot wins: low, and close to other parts.');
    }
    function look(e) {
      var g = root.querySelector('g').getScreenCTM().inverse(), p = new DOMPoint(e.clientX, e.clientY).matrixTransform(g), list = map(turned), near = null, far = 1e9;
      list.forEach(function (q) { var r = Math.hypot(q.x + 0.5 - p.x, q.y + 0.5 - p.y); if (r < far) { far = r; near = q; } });
      if (!point || near.x !== point.x || near.y !== point.y) { point = near; paint(); }
    }
    f.stage.replaceChildren(el('div'));
    f.stage.addEventListener('pointermove', look); f.stage.addEventListener('pointerdown', look);
    f.stage.addEventListener('pointerleave', function () { point = null; paint(); });
    f.bar([T.button('Place it', function () {
      point = null; var win = best(); if (!put(win)) { f.say('The box is full for this part.'); return; } paint();
    }, 'sf-run'), T.button('Turn', function () { turned = (turned + 1) % 4; point = null; paint(); }), T.button('Start again', reset),
      el('span', { text: 'Place it also tries the other three right angles.' })]);
    reset();
    return Promise.resolve();
  });

  // ---- the real solver ----------------------------------------------------------------------------------------------------
  function prism(name, ring, height) {
    var n = ring.length, v = [], t = [], i;
    [0, height].forEach(function (z) { ring.forEach(function (p) { v.push([p[0], p[1], z]); }); });
    for (i = 1; i < n - 1; i++) t.push([0, i + 1, i], [n, n + i, n + i + 1]);
    var faces = [ring.map(function (_, k) { return n - 1 - k; }), ring.map(function (_, k) { return n + k; })];
    for (i = 0; i < n; i++) { var j = (i + 1) % n; t.push([i, j, n + j], [i, n + j, n + i]); faces.push([i, j, n + j, n + i]); }
    var area = 0; ring.forEach(function (p, k) { var q = ring[(k + 1) % n]; area += p[0] * q[1] - q[0] * p[1]; });
    return { name: name, vertices: v, faces: t, sides: faces, round: n > 10, volume: area / 2 * height };
  }
  function round(r, n) { var c = []; for (var i = 0; i < n; i++) c.push([r + r * Math.cos(2 * Math.PI * i / n), r + r * Math.sin(2 * Math.PI * i / n)]); return c; }
  var MESHES = [prism('angle', [[0, 0], [44, 0], [44, 15], [15, 15], [15, 40], [0, 40]], 22), prism('stairs', [[0, 0], [42, 0], [42, 14], [28, 14], [28, 28], [14, 28], [14, 42], [0, 42]], 16),
    prism('wedge', [[0, 0], [34, 0], [0, 30]], 30), prism('disc', round(15, 20), 14), prism('block', [[0, 0], [22, 0], [22, 22], [0, 22]], 18)];
  var COUNT = [5, 4, 6, 5, 6], BOX = [100, 100, 100];

  function viewer(host) {
    var canvas = el('canvas', { class: 'sf-3d', tabindex: '0', role: 'img', 'aria-label': 'The packed box. Drag or use the arrow keys to turn it.' });
    host.replaceChildren(canvas);
    var gl = canvas.getContext('webgl', { antialias: true }); if (!gl) return null;
    function shader(type, s) { var h = gl.createShader(type); gl.shaderSource(h, s); gl.compileShader(h); return h; }
    var program = gl.createProgram();
    gl.attachShader(program, shader(gl.VERTEX_SHADER, 'attribute vec3 p;attribute vec4 c;uniform mat4 m;varying vec4 k;void main(){gl_Position=m*vec4(p,1.);k=c;}'));
    gl.attachShader(program, shader(gl.FRAGMENT_SHADER, 'precision mediump float;varying vec4 k;void main(){gl_FragColor=k;}'));
    gl.linkProgram(program); gl.useProgram(program);
    var buffer = gl.createBuffer(), P = gl.getAttribLocation(program, 'p'), C = gl.getAttribLocation(program, 'c'), M = gl.getUniformLocation(program, 'm');
    gl.bindBuffer(gl.ARRAY_BUFFER, buffer); gl.enableVertexAttribArray(P); gl.enableVertexAttribArray(C);
    gl.vertexAttribPointer(P, 3, gl.FLOAT, false, 28, 0); gl.vertexAttribPointer(C, 4, gl.FLOAT, false, 28, 12);
    gl.enable(gl.DEPTH_TEST); gl.enable(gl.POLYGON_OFFSET_FILL); gl.polygonOffset(1, 1);
    var yaw = -0.6, tilt = 0.5, triangles = 0, lines = 0, held = null;
    function render() {
      var w = canvas.clientWidth, h = canvas.clientHeight, r = Math.min(2, window.devicePixelRatio || 1);
      if (!w) return;
      if (canvas.width !== Math.round(w * r)) { canvas.width = Math.round(w * r); canvas.height = Math.round(h * r); }
      gl.viewport(0, 0, canvas.width, canvas.height); gl.clearColor(0.922, 0.922, 0.914, 1); gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT);
      var s = 1 / 88, sx = s * Math.min(1, h / w), sy = sx * w / h, a = Math.cos(yaw), b = Math.sin(yaw), c = Math.cos(tilt), d = Math.sin(tilt), o = BOX.map(function (v) { return v / 2; });
      // right = (a, b, 0), up = (-b d, a d, c), towards the viewer = (b c, -a c, d)
      var R = [a, b, 0], U = [-b * d, a * d, c], V = [b * c, -a * c, d], dot = function (q) { return q[0] * o[0] + q[1] * o[1] + q[2] * o[2]; }, z = -1 / 200;
      gl.uniformMatrix4fv(M, false, [R[0] * sx, U[0] * sy, V[0] * z, 0, R[1] * sx, U[1] * sy, V[1] * z, 0, R[2] * sx, U[2] * sy, V[2] * z, 0, -dot(R) * sx, -dot(U) * sy, -dot(V) * z, 1]);
      gl.drawArrays(gl.TRIANGLES, 0, triangles); gl.drawArrays(gl.LINES, triangles, lines);
    }
    canvas.addEventListener('pointerdown', function (e) { held = [e.clientX, e.clientY, yaw, tilt]; canvas.setPointerCapture(e.pointerId); });
    canvas.addEventListener('pointermove', function (e) { if (!held) return; yaw = held[2] - (e.clientX - held[0]) / 130; tilt = Math.max(0.05, Math.min(1.5, held[3] + (e.clientY - held[1]) / 130)); render(); });
    canvas.addEventListener('pointerup', function () { held = null; }); canvas.addEventListener('pointercancel', function () { held = null; });
    canvas.addEventListener('keydown', function (e) { var k = { ArrowLeft: [0.12, 0], ArrowRight: [-0.12, 0], ArrowUp: [0, 0.1], ArrowDown: [0, -0.1] }[e.key]; if (k) { e.preventDefault(); yaw += k[0]; tilt = Math.max(0.05, Math.min(1.5, tilt + k[1])); render(); } });
    if (window.ResizeObserver) new ResizeObserver(render).observe(canvas);
    return function (parts) {                              // [{ mesh, move, rotation, hot }]
      var tri = [], line = [], grey = [0.52, 0.51, 0.48, 1];
      function push(list, p, c) { list.push(p[0], p[1], p[2], c[0], c[1], c[2], 1); }
      parts.forEach(function (q) {
        var v = q.mesh.vertices.map(function (p) { return [0, 1, 2].map(function (r) { return q.rotation[3 * r] * p[0] + q.rotation[3 * r + 1] * p[1] + q.rotation[3 * r + 2] * p[2] + q.move[r]; }); });
        var edge = {};
        q.mesh.faces.forEach(function (t) {
          var a = v[t[0]], b = v[t[1]], c = v[t[2]], u = [b[0] - a[0], b[1] - a[1], b[2] - a[2]], w = [c[0] - a[0], c[1] - a[1], c[2] - a[2]];
          var n = [u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0]], l = Math.hypot(n[0], n[1], n[2]) || 1;
          var g = 0.10 + 0.13 * (n[2] / l + 1) / 2 + 0.05 * (n[0] / l + 1) / 2, k = q.hot ? [0.846 * (0.7 + g), 0.106 * (0.7 + g), 0.377 * (0.7 + g)] : [g, g, g];
          push(tri, a, k); push(tri, b, k); push(tri, c, k);
        });
        q.mesh.sides.forEach(function (s, i) {
          s.forEach(function (_, k) {
            if (q.mesh.round && i > 1 && k % 2) return;     // no lines down a curved side
            push(line, v[s[k]], [0.92, 0.92, 0.91]); push(line, v[s[(k + 1) % s.length]], [0.92, 0.92, 0.91]);
          });
        });
      });
      var X = BOX[0], Y = BOX[1], Z = BOX[2], c = [[0, 0, 0], [X, 0, 0], [X, Y, 0], [0, Y, 0], [0, 0, Z], [X, 0, Z], [X, Y, Z], [0, Y, Z]];
      [[0, 1], [1, 2], [2, 3], [3, 0], [4, 5], [5, 6], [6, 7], [7, 4], [0, 4], [1, 5], [2, 6], [3, 7]].forEach(function (e) { push(line, c[e[0]], grey); push(line, c[e[1]], grey); });
      triangles = tri.length / 7; lines = line.length / 7;
      gl.bufferData(gl.ARRAY_BUFFER, new Float32Array(tri.concat(line)), gl.STATIC_DRAW); render();
    };
  }

  F.add('pack3d', function (figure) {
    if (!window.OpenNestLive || !OpenNestLive.supported()) return Promise.reject(new Error('This browser cannot run the solver.'));
    var f = T.frame(figure), host = el('div'), set = { resolution: 32, orientations: 4, clearance: 3 }, sorted = [], run = null, show;
    f.stage.replaceChildren(host); show = viewer(host);
    if (!show) return Promise.reject(new Error('This browser cannot draw in 3D.'));
    function draw(n) { show(sorted.slice(0, n).map(function (q, i) { return { mesh: MESHES[q.part], move: q.move, rotation: q.rotation, hot: i === n - 1 && n < sorted.length }; })); if (sorted.length && n && n < sorted.length) f.say('Part ' + n + ' of ' + sorted.length + ': ' + MESHES[sorted[n - 1].part].name + '.'); }
    function solve() {
      if (run) run.stop();
      f.say('Working.');
      var mine = run = OpenNestLive.nest3d({ parts: MESHES.map(function (m, i) { return { vertices: m.vertices, faces: m.faces, copies: COUNT[i] }; }), container: BOX, options: set });
      run.then(function (r) {
        if (mine !== run || r.stopped) return; run = null;
        sorted = r.placements.filter(function (p) { return p.placed; }).sort(function (a, b) { return MESHES[b.part].volume - MESHES[a.part].volume; });
        var top = 0; sorted.forEach(function (q) { MESHES[q.part].vertices.forEach(function (p) { top = Math.max(top, q.rotation[6] * p[0] + q.rotation[7] * p[1] + q.rotation[8] * p[2] + q.move[2]); }); });
        steps.set(sorted.length); draw(sorted.length);
        f.say('<b>' + r.placed + ' of ' + r.requested + ' parts, ' + Math.round(top) + ' high</b>, in ' + (r.milliseconds / 1000).toFixed(1) + ' s. One voxel is ' + (100 / set.resolution).toFixed(1) + '. Drag the box to turn it.');
      }, function (e) { f.say('Error: ' + e.message); });
    }
    var steps = T.slider('Parts', 0, COUNT.reduce(function (a, b) { return a + b; }), 1, 0, function (n) { draw(Math.min(n, sorted.length)); }, null, true);
    f.bar([T.button('Run', solve, 'sf-run'), T.choice('Resolution', [16, 24, 32, 48], 2, function (i) { set.resolution = [16, 24, 32, 48][i]; }),
      T.choice('Orientations', [1, 4, 6, 24], 1, function (i) { set.orientations = [1, 4, 6, 24][i]; }), T.choice('Clearance', [0, 3, 6], 1, function (i) { set.clearance = [0, 3, 6][i]; })]);
    f.bar([steps]);
    show([]); f.say('26 parts and a box of 100 x 100 x 100. Press <b>Run</b>: the real solver works on your computer.');
    return Promise.resolve();
  });
})();

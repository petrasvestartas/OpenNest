/* Interactive figures of the solver pages. A figure is <figure class="sf" data-sf="NAME"> with a still picture inside; it
   starts when it comes near the screen. Stored results are in data/ (tools/web/figures.mjs), live ones come from
   opennest_live.js. No libraries. */
(function () {
  'use strict';
  if (window.OpenNestFigures) return;
  var base = new URL('.', document.currentScript.src).href, files = {}, figures = {}, serial = 0;
  var still = window.matchMedia('(prefers-reduced-motion: reduce)');

  // ---- helpers ---------------------------------------------------------------------------------------------------
  function data(name) {
    return files[name] = files[name] || fetch(base + 'data/' + name + '.json').then(function (r) {
      if (!r.ok) throw new Error(name); return r.json();
    }).catch(function (e) { files[name] = null; throw e; });
  }
  function el(tag, attributes, children) {
    var e = document.createElement(tag);
    for (var k in attributes || {}) {
      if (k === 'text') e.textContent = attributes[k]; else if (k === 'html') e.innerHTML = attributes[k];
      else if (k.slice(0, 2) === 'on') e.addEventListener(k.slice(2), attributes[k]);
      else if (attributes[k] !== false && attributes[k] !== null) e.setAttribute(k, attributes[k]);
    }
    (children || []).forEach(function (c) { if (c) e.append(c); });
    return e;
  }
  function f1(v) { return Math.round(v * 10) / 10; }
  function f2(v) { return Math.round(v * 100) / 100; }
  function loop(ring) { return 'M' + ring.map(function (p) { return f2(p[0]) + ' ' + f2(p[1]); }).join('L') + 'Z'; }
  function loops(rings) { return rings.map(loop).join(''); }
  function turn(ring, x, y, angle, mirrored) {
    var a = angle * Math.PI / 180, c = Math.cos(a), s = Math.sin(a), f = mirrored ? -1 : 1;
    return ring.map(function (p) { return [c * f * p[0] - s * p[1] + x, s * f * p[0] + c * p[1] + y]; });
  }
  function shape(part, x, y, angle, mirrored) { return loops([part.outline].concat(part.holes || []).map(function (r) { return turn(r, x, y, angle, mirrored); })); }
  function box(ring) {
    var b = [Infinity, Infinity, -Infinity, -Infinity];
    ring.forEach(function (p) { b[0] = Math.min(b[0], p[0]); b[1] = Math.min(b[1], p[1]); b[2] = Math.max(b[2], p[0]); b[3] = Math.max(b[3], p[1]); });
    return b;
  }
  function area(ring) {
    var s = 0; ring.forEach(function (p, i) { var q = ring[(i + 1) % ring.length]; s += p[0] * q[1] - q[0] * p[1]; });
    return Math.abs(s) / 2;
  }
  function partArea(part) { return area(part.outline) - (part.holes || []).reduce(function (s, h) { return s + area(h); }, 0); }
  function centre(rings) {                                 // a point well inside, for the number of a part
    var b = box(rings[0]), best = null, far = -1;
    for (var i = 1; i < 20; i++) for (var j = 1; j < 20; j++) {
      var p = [b[0] + (b[2] - b[0]) * i / 20, b[1] + (b[3] - b[1]) * j / 20];
      if (!insideAll(p, rings)) continue;
      var d = near(p, rings).d; if (d > far) { far = d; best = p; }
    }
    return { p: best || rings[0][0], r: far };
  }
  function inside(p, ring) {
    var r = false;
    for (var i = 0, j = ring.length - 1; i < ring.length; j = i++) {
      var a = ring[i], b = ring[j];
      if (a[1] > p[1] !== b[1] > p[1] && p[0] < (b[0] - a[0]) * (p[1] - a[1]) / (b[1] - a[1]) + a[0]) r = !r;
    }
    return r;
  }
  function insideAll(p, rings) { return rings.reduce(function (r, ring) { return r !== inside(p, ring); }, false); }
  function near(p, rings) {                                // nearest point on the outlines
    var best = { d: Infinity, p: p };
    rings.forEach(function (ring) {
      ring.forEach(function (a, i) {
        var b = ring[(i + 1) % ring.length], dx = b[0] - a[0], dy = b[1] - a[1], n = dx * dx + dy * dy;
        var t = n ? Math.max(0, Math.min(1, ((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / n)) : 0;
        var q = [a[0] + t * dx, a[1] + t * dy], d = Math.hypot(p[0] - q[0], p[1] - q[1]);
        if (d < best.d) best = { d: d, p: q };
      });
    });
    return best;
  }

  // An svg with y upwards, like the sheet in Rhino. inner: markup in sheet coordinates.
  function svg(x0, y0, x1, y1, inner, label) {
    return '<svg viewBox="' + [f2(x0), 0, f2(x1 - x0), f2(y1 - y0)].join(' ') + '" role="img" aria-label="' + (label || 'Drawing of a sheet with parts') + '"><g transform="matrix(1 0 0 -1 0 ' + f2(y1) + ')">' + inner + '</g></svg>';
  }
  function rect(x, y, w, h, c) { return '<rect class="' + c + '" x="' + f2(x) + '" y="' + f2(y) + '" width="' + f2(Math.max(0, w)) + '" height="' + f2(Math.max(0, h)) + '"/>'; }
  function path(d, c) { return '<path class="' + c + '" d="' + d + '"/>'; }
  function text(x, y, s, c, size) { return '<text class="' + c + '" transform="matrix(1 0 0 -1 ' + f2(x) + ' ' + f2(y) + ')"' + (size ? ' font-size="' + size + '"' : '') + '>' + s + '</text>'; }
  function turned(part, x, y, a) { return [part.outline].concat(part.holes || []).map(function (r) { return turn(r, x, y, a); }); }
  function number(rings, n) { var c = centre(rings), s = Math.min(15, Math.max(8, c.r * 1.15)); return text(c.p[0], c.p[1] - s * 0.36, n, 'sf-num', s); }
  function draw(host, markup) { host.innerHTML = markup; return host.firstElementChild; }
  // Pointer position in sheet coordinates.
  function at(event, root) {
    var g = root.querySelector('g'), m = g.getScreenCTM().inverse(), p = new DOMPoint(event.clientX, event.clientY).matrixTransform(m);
    return [p.x, p.y];
  }

  // The area where parts lie on each other, in the accent colour. items: [{ d: path, b: box }]
  function overlaps(items) {
    var out = '', id = 'sf' + (++serial) + '-';
    items.forEach(function (a, i) {
      items.slice(0, i).forEach(function (b, j) {
        if (a.b[0] >= b.b[2] || b.b[0] >= a.b[2] || a.b[1] >= b.b[3] || b.b[1] >= a.b[3]) return;
        var name = id + i + '-' + j;
        out += '<clipPath id="' + name + '"><path clip-rule="evenodd" d="' + b.d + '"/></clipPath><path class="sf-hit" clip-path="url(#' + name + ')" d="' + a.d + '"/>';
      });
    });
    return out;
  }

  // ---- controls --------------------------------------------------------------------------------------------------
  function button(label, action, more) { return el('button', { type: 'button', class: 'sf-b ' + (more || ''), onclick: action, text: label }); }
  function choice(label, names, start, action) {
    var set = el('div', { class: 'sf-seg', role: 'group', 'aria-label': label });
    names.forEach(function (n, i) {
      set.append(el('button', { type: 'button', 'aria-pressed': i === start, text: n, onclick: function () {
        Array.prototype.forEach.call(set.children, function (b, k) { b.setAttribute('aria-pressed', k === i); });
        action(i);
      } }));
    });
    return el('div', { class: 'sf-field' }, [el('span', { text: label }), set]);
  }
  function slider(label, min, max, step, value, action, show, wide) {
    show = show || function (v) { return v; };
    var out = el('output', { text: show(value) });
    var input = el('input', { type: 'range', min: min, max: max, step: step, value: value, 'aria-label': label, oninput: function () { out.textContent = show(+input.value); action(+input.value); } });
    var field = el('label', { class: 'sf-field' + (wide ? ' sf-wide' : '') }, [el('span', { text: label }), input, out]);
    field.set = function (v) { input.value = v; out.textContent = show(v); };
    return field;
  }
  // Steps through 0..last: play, slider. A figure that leaves the page or the screen stops.
  function player(figure, last, label, show, pace, action) {
    var now = 0, timer = 0, play = button('Play', function () { timer ? stop() : start(); }, 'sf-play');
    var move = slider(label, 0, last, 1, 0, function (v) { stop(); go(v); }, show, true);
    function go(v) { now = Math.max(0, Math.min(last, v)); move.set(now); action(now); }
    function stop() { clearTimeout(timer); timer = 0; play.textContent = 'Play'; }
    function tick() {
      if (!figure.isConnected || now >= last) { stop(); return; }
      go(now + 1); timer = setTimeout(tick, typeof pace === 'function' ? pace(now) : pace);
    }
    function start() { if (now >= last) go(0); play.textContent = 'Pause'; timer = setTimeout(tick, 250); }
    figure.sfStop = stop;
    return { nodes: [play, button('‹', function () { stop(); go(now - 1); }), button('›', function () { stop(); go(now + 1); }), move], go: go, stop: stop, now: function () { return now; } };
  }

  // Gives a figure its parts: say (one sentence), stage (drawing), bars (controls).
  function frame(figure) {
    var stage = figure.querySelector('.sf-stage'), say = figure.querySelector('.sf-say'), last = stage;
    say.setAttribute('aria-live', 'polite');
    return {
      figure: figure, stage: stage,
      say: function (t) { if (say.innerHTML !== t) say.innerHTML = t; },
      bar: function (nodes) { var b = el('div', { class: 'sf-bar' }, nodes); last.after(b); last = b; return b; }
    };
  }

  // ---- OpenNest2: where a part may go -------------------------------------------------------------------------------
  figures.nofit = function (figure) {
    return Promise.all([data('nofit'), data('kit')]).then(function (all) {
      var d = all[0], kit = all[1], f = frame(figure), scene = 0, angle = 0, dot = [70, 150], showFree = true, root, moving, dragged = null;
      f.stage.replaceChildren(el('div'));
      function part() { return kit[d.scenes[scene].moving].outline; }
      function state() { return d.scenes[scene].angles[angle / d.step]; }
      function paint() {
        var s = state(), sc = d.scenes[scene], inner = rect(0, 0, d.width, d.height, 'sf-sheet');
        if (showFree) inner += path(loops(s.allowed), 'sf-free');
        sc.placed.forEach(function (p) { inner += path(loop(turn(kit[p[0]].outline, p[1], p[2], p[3])), 'sf-part'); });
        s.noFit.forEach(function (l) { inner += path(loops(l), 'sf-nofit' + (sc.placed.length > 1 ? ' sf-thin' : '')); });
        inner += '<g class="sf-drag" tabindex="0" role="application" aria-label="The part to place. Arrow keys move it, R turns it."></g>';
        root = draw(f.stage.firstElementChild, svg(0, 0, d.width, d.height, inner, 'A sheet with fixed parts and one part to move'));
        moving = root.querySelector('.sf-drag');
        moving.addEventListener('pointerdown', function (e) {
          var p = at(e, root); dragged = [dot[0] - p[0], dot[1] - p[1]]; moving.setPointerCapture(e.pointerId); e.preventDefault(); moving.focus({ preventScroll: true });
        });
        moving.addEventListener('pointermove', function (e) { if (!dragged) return; var p = at(e, root); go([p[0] + dragged[0], p[1] + dragged[1]], true); });
        moving.addEventListener('pointerup', function () { dragged = null; });
        moving.addEventListener('pointercancel', function () { dragged = null; });
        moving.addEventListener('keydown', function (e) {
          var k = { ArrowLeft: [-2, 0], ArrowRight: [2, 0], ArrowUp: [0, 2], ArrowDown: [0, -2] }[e.key];
          if (k) { e.preventDefault(); go([dot[0] + k[0], dot[1] + k[1]], false); }
          if (e.key === 'r' || e.key === 'R') { angle = (angle + d.step) % 360; turner.set(angle); paint(); moving.focus(); }
        });
        go(dot, false);
      }
      function go(p, snap) {
        var s = state(), edge = near(p, s.allowed);
        if (snap && edge.d < 5) p = edge.p;
        // Keep the part on the drawing.
        var b = box(turn(part(), 0, 0, angle)), o = turn([part()[0]], 0, 0, angle)[0];
        dot = [Math.max(o[0] - b[0] - 25, Math.min(d.width + 25 - b[2] + o[0], p[0])), Math.max(o[1] - b[1] - 25, Math.min(d.height + 25 - b[3] + o[1], p[1]))];
        var ring = turn(part(), dot[0] - o[0], dot[1] - o[1], angle), d0 = loop(ring), items = d.scenes[scene].placed.map(function (q) {
          var r = turn(kit[q[0]].outline, q[1], q[2], q[3]); return { d: loop(r), b: box(r) };
        });
        var hits = '';
        items.forEach(function (q) { hits += overlaps([q, { d: d0, b: box(ring) }]); });
        moving.innerHTML = path(d0, 'sf-part') + hits + '<circle class="sf-dot" cx="' + f2(dot[0]) + '" cy="' + f2(dot[1]) + '" r="4.5"/>';
        edge = near(dot, s.allowed);
        var free = insideAll(dot, s.allowed), blocked = s.noFit.some(function (l) { return insideAll(dot, l); });
        f.say(edge.d < 0.3 ? '<b>Touching.</b> The dot lies exactly on a line. These are the places a tight nest needs.'
          : free ? '<b>Free.</b> The dot is outside every pink line, so the part overlaps nothing.'
          : blocked ? '<b>Overlap.</b> The dot is inside a pink line, so the parts lie on each other.'
          : '<b>Off the sheet.</b> The dot is outside the pink area, so the part crosses the sheet edge.');
      }
      var turner = slider('Turn', 0, 345, d.step, 0, function (v) { angle = v; paint(); }, function (v) { return v + '°'; });
      f.bar([choice('Fixed parts', d.scenes.map(function (s) { return s.name; }), 0, function (i) { scene = i; dot = i ? [150, 60] : [70, 150]; paint(); }), turner,
        choice('Allowed area', ['Show', 'Hide'], 0, function (i) { showFree = !i; paint(); })]);
      paint();
    });
  };

  // ---- OpenNest2: one part after another ----------------------------------------------------------------------------
  figures.steps = function (figure) {
    return Promise.all([data('steps'), data('kit')]).then(function (all) {
      var d = all[0], kit = all[1], f = frame(figure), rule = 0, ghost = null;
      var words = { gravity: 'Twice the width of all placed parts plus their height', box: 'The area of the rectangle around all placed parts',
        squeeze: 'The area inside a rubber band around all placed parts', 'bottom left': 'As far left as possible, then as low as possible' };
      f.stage.replaceChildren(el('div'));
      function show(n) {
        var list = d.rules[rule].steps, inner = rect(0, 0, d.width, d.height, 'sf-sheet'), step = n ? list[n - 1] : null;
        if (step) inner += path(loops(step.allowed), 'sf-free');
        list.slice(0, n).forEach(function (s, i) {
          var ring = turn(kit[s.part].outline, s.x, s.y, s.angle);
          inner += path(shape(kit[s.part], s.x, s.y, s.angle), 'sf-part' + (i === n - 1 ? ' sf-now' : '')) + number(turned(kit[s.part], s.x, s.y, s.angle), i + 1);
        });
        if (step && step.tries) step.tries.forEach(function (t) { inner += '<circle class="sf-hit" cx="' + t[0] + '" cy="' + t[1] + '" r="1.7"/>'; });
        if (step) { var o = turn([kit[step.part].outline[0]], step.x, step.y, step.angle)[0]; inner += '<circle class="sf-dot" cx="' + f2(o[0]) + '" cy="' + f2(o[1]) + '" r="4"/>'; }
        inner += '<g class="sf-preview"></g>';
        var root = draw(f.stage.firstElementChild, svg(0, 0, d.width, d.height, inner, 'Sheet after ' + n + ' placed parts'));
        tell(null);
        if (!step || !step.tries) return;
        root.addEventListener('pointermove', look); root.addEventListener('pointerdown', look);
        root.addEventListener('pointerleave', function () { root.querySelector('.sf-preview').innerHTML = ''; tell(null); });
        function look(e) {
          var p = at(e, root), best = null, far = 14;
          step.tries.forEach(function (t) { var r = Math.hypot(t[0] - p[0], t[1] - p[1]); if (r < far) { far = r; best = t; } });
          var o0 = turn([kit[step.part].outline[0]], 0, 0, step.angle)[0];
          root.querySelector('.sf-preview').innerHTML = best ? path(shape(kit[step.part], best[0] - o0[0], best[1] - o0[1], step.angle), 'sf-ghost') : '';
          tell(best);
        }
        function tell(t) {
          if (t && rule !== 3) f.say('This place: score <b>' + Math.round(t[2]) + '</b>. The chosen one: <b>' + Math.round(step.score) + '</b>. Lower wins.');
          else if (t) f.say('This place lies further right, or further up, than the chosen one.');
          else if (!n) f.say('An empty sheet. Press Play, or use the slider.');
          else if (n === 1) f.say('<b>Part 1</b>, the largest, goes to the left edge, as low as possible.');
          else f.say('<b>Part ' + n + '.</b> The solver compares ' + step.tries.length + ' places at this angle, the small dots, and other angles as well. Point at a dot to see its score.');
        }
      }
      var steps = player(figure, d.rules[0].steps.length, 'Part', function (v) { return v + ' / ' + d.rules[rule].steps.length; }, 900, show);
      f.bar(steps.nodes);
      var rules = f.bar([choice('Packing', ['Gravity', 'Box', 'Squeeze', 'Bottom Left'], 0, function (i) { rule = i; note.textContent = words[d.rules[i].name] + '.'; steps.go(steps.now()); })]);
      var note = el('span', { text: words.gravity + '.' }); rules.append(note);
      steps.go(4);
    });
  };

  // ---- OpenNest2: the genetic search --------------------------------------------------------------------------------
  figures.generations = function (figure) {
    return Promise.all([data('generations'), data('kit')]).then(function (all) {
      var d = all[0], kit = all[1], f = frame(figure), runs = d.runs, sheet = d.width * d.height;
      var used = runs.map(function (r) { var s = {}; r.p.forEach(function (p) { if (p[1] >= 0) s[p[1]] = 1; }); return Object.keys(s).length; });
      var most = Math.max.apply(null, used), least = Math.min.apply(null, used), top = runs[runs.length - 1].g, best = [], b = 0;
      runs.forEach(function (r, i) { if (r.f < runs[b].f) b = i; best.push(b); });
      // Height in the chart: a band per number of sheets, inside it the rest of the score.
      var rest = runs.map(function (r, i) { return r.f - used[i] * sheet; }), W = 300, band = 62, H = band * (most - least + 1) + 22;
      function y(i) {
        var same = rest.filter(function (_, k) { return used[k] === used[i]; }), lo = Math.min.apply(null, same), hi = Math.max.apply(null, same);
        return (most - used[i]) * band + 12 + (hi > lo ? (hi - rest[i]) / (hi - lo) : 0.5) * (band - 24);
      }
      function x(i) { return 46 + (runs[i].g + (runs[i].i || 0)) / (top + 1) * (W - 54); }
      var per = {}; runs.forEach(function (r) { r.i = (per[r.g] = (per[r.g] || 0) + 1) - 1; }); runs.forEach(function (r) { r.i = (r.i + 0.5) / per[r.g] * 0.8; });
      var left = el('div'), right = el('div'), strip = el('div', { class: 'sf-order' });
      f.stage.classList.add('sf-two'); f.stage.replaceChildren(left, right);
      function chart(n) {
        var s = '<svg viewBox="0 0 ' + W + ' ' + H + '" role="img" aria-label="Score of every layout, generation by generation">';
        for (var k = least; k <= most; k++) {
          var y0 = (most - k) * band;
          s += '<path class="sf-axis" d="M44 ' + (y0 + band) + 'H' + W + '"/><text class="sf-lab" x="0" y="' + (y0 + band / 2 + 4) + '" style="font-size:9px">' + k + (k > 1 ? ' sheets' : ' sheet') + '</text>';
        }
        s += '<text class="sf-lab" x="46" y="' + (H - 6) + '" style="font-size:9px">Generation 1</text><text class="sf-lab" text-anchor="end" x="' + W + '" y="' + (H - 6) + '" style="font-size:9px">' + (top + 1) + '</text>';
        var line = ''; for (var i = 0; i <= n; i++) line += (i ? 'H' + f1(x(i)) + 'V' : 'M' + f1(x(0)) + ' ') + f1(y(best[i]));
        s += '<path class="sf-curve" d="' + line + '"/>';
        runs.forEach(function (r, i) { s += '<circle class="sf-try' + (i === n ? ' sf-on' : best[i] === i && i <= n ? ' sf-best' : '') + '" data-i="' + i + '" cx="' + f1(x(i)) + '" cy="' + f1(y(i)) + '" r="' + (i === n ? 4 : 2.6) + '"' + (i > n ? ' opacity=".35"' : '') + '/>'; });
        return s + '</svg>';
      }
      function show(n) {
        var r = runs[n], gap = 14, wide = most * d.width + (most - 1) * gap, inner = '';
        for (var k = 0; k < most; k++) inner += rect(k * (d.width + gap), 0, d.width, d.height, 'sf-sheet');
        r.p.forEach(function (p, i) { if (p[1] >= 0) inner += path(shape(kit[d.parts[p[0]]], p[2] + p[1] * (d.width + gap), p[3], p[4]), 'sf-part'); });
        r.p.forEach(function (p, i) { if (p[1] >= 0) inner += number(turned(kit[d.parts[p[0]]], p[2] + p[1] * (d.width + gap), p[3], p[4]), i + 1); });
        left.innerHTML = svg(0, 0, wide, d.height, inner, 'Layout ' + (n + 1));
        right.innerHTML = chart(n);
        strip.innerHTML = r.p.map(function (p) {
          var part = kit[d.parts[p[0]]], q = box(turn(part.outline, 0, 0, p[4])), m = Math.max(q[2] - q[0], q[3] - q[1], 70) * 0.58;
          return '<svg viewBox="' + [-m, -m, 2 * m, 2 * m].map(f1).join(' ') + '" aria-hidden="true"><g transform="scale(1 -1)">' +
            path(shape(part, -(q[0] + q[2]) / 2, -(q[1] + q[3]) / 2, p[4]), 'sf-part') + '</g></svg>';
        }).join('');
        f.say('Generation ' + (r.g + 1) + ', layout ' + (n + 1) + ' of ' + runs.length + ': <b>' + used[n] + (used[n] > 1 ? ' sheets' : ' sheet') + '</b>' +
          (best[n] === n ? n ? ', <b>the best so far</b>.' : ', the starting order: largest part first.' : ', not better than layout ' + (best[n] + 1) + '.'));
      }
      right.addEventListener('click', function (e) { var i = e.target.getAttribute && e.target.getAttribute('data-i'); if (i !== null) { steps.stop(); steps.go(+i); } });
      var steps = player(figure, runs.length - 1, 'Layout', function (v) { return v + 1; }, function (n) { return best[n] === n ? 1100 : 160; }, show);
      f.bar(steps.nodes.concat([button('Next better one', function () { steps.stop(); var n = steps.now() + 1; while (n < runs.length - 1 && best[n] !== n) n++; steps.go(n < runs.length ? n : 0); })]));
      f.bar([el('span', { text: 'Order and angles of this layout:' }), strip]);
      steps.go(0);
    });
  };

  // ---- OpenNestCollision: how overlap is measured ---------------------------------------------------------------------
  figures.circles = function (figure) {
    return Promise.all([data('circles'), data('kit')]).then(function (all) {
      var c = all[0], kit = all[1], f = frame(figure), root, held = null, W = 260, H = 130, show = true;
      var a = { n: 'bracket', x: 60, y: 28, a: 0 }, b = { n: 'clamp', x: 110, y: 48, a: 0 };
      f.stage.replaceChildren(el('div'));
      function round(p) { return turn(c[p.n].map(function (q) { return [q[0], q[1]]; }), p.x, p.y, p.a).map(function (q, i) { return [q[0], q[1], c[p.n][i][2]]; }); }
      function measure() {
        var A = round(a), B = round(b), sum = 0, dx = 0, dy = 0;
        A.forEach(function (p) { B.forEach(function (q) {
          var d = Math.hypot(p[0] - q[0], p[1] - q[1]), deep = p[2] + q[2] - d;
          if (deep > 0) { var w = deep * Math.min(p[2], q[2]); sum += w; dx += w * (q[0] - p[0]) / (d || 1); dy += w * (q[1] - p[1]) / (d || 1); }
        }); });
        return { v: Math.sqrt(Math.PI * sum), x: dx, y: dy };
      }
      function paint() {
        var pa = turn(kit[a.n].outline, a.x, a.y, a.a), pb = turn(kit[b.n].outline, b.x, b.y, b.a), m = measure();
        var inner = rect(0, 0, W, H, 'sf-sheet') + path(loop(pa), 'sf-part');
        inner += '<g class="sf-drag" tabindex="0" role="application" aria-label="Movable part. Arrow keys move it.">' + path(loop(pb), 'sf-part') + '</g><g pointer-events="none">';
        inner += overlaps([{ d: loop(pa), b: box(pa) }, { d: loop(pb), b: box(pb) }]);
        if (show) round(a).concat(round(b)).forEach(function (q) { inner += '<circle cx="' + f1(q[0]) + '" cy="' + f1(q[1]) + '" r="' + f1(q[2]) + '" fill="none" stroke="#fff" stroke-width=".7" stroke-opacity=".75"/>'; });
        inner += '</g>' + rect(8, 7, W - 16, 5, 'sf-grey') + '<rect class="sf-hit" x="8" y="7" height="5" width="' + f1(Math.min(1, m.v / 110) * (W - 16)) + '"/>';
        if (!root) {
          root = draw(f.stage.firstElementChild, svg(0, 0, W, H, inner, 'Two parts drawn as circles'));
          root.addEventListener('pointerdown', function (e) { if (!e.target.closest('.sf-drag')) return; var p = at(e, root); held = [b.x - p[0], b.y - p[1]]; root.setPointerCapture(e.pointerId); e.preventDefault(); });
          root.addEventListener('pointermove', function (e) { if (!held) return; var p = at(e, root); move(p[0] + held[0], p[1] + held[1]); });
          root.addEventListener('pointerup', function () { held = null; }); root.addEventListener('pointercancel', function () { held = null; });
          root.addEventListener('keydown', function (e) { var k = { ArrowLeft: [-2, 0], ArrowRight: [2, 0], ArrowUp: [0, 2], ArrowDown: [0, -2] }[e.key]; if (k) { e.preventDefault(); move(b.x + k[0], b.y + k[1]); root.querySelector('.sf-drag').focus(); } });
        } else root.querySelector('g').innerHTML = inner;
        f.say(m.v < 0.5 ? '<b>No overlap measured.</b> The circles of the two parts do not cross.' : 'Overlap <b>' + Math.round(m.v) + '</b>. ' + (m.v > 60 ? 'Large circles cross deeply: the parts must move far.' : 'Only a little: a small step is enough.'));
        return m;
      }
      function move(x, y) { b.x = Math.max(-10, Math.min(W - 68, x)); b.y = Math.max(16, Math.min(H - 44, y)); return paint(); }
      // The solver tries many random places; for two parts, the best of 25 small random steps shows the same thing.
      var busy = 0;
      function push() {
        var tries = 0; cancelAnimationFrame(busy);
        (function step() {
          var now = measure().v; if (now < 0.5 || ++tries > 80 || !figure.isConnected) { paint(); return; }
          var best = now, at0 = [b.x, b.y], to = at0;
          for (var k = 0; k < 25; k++) { b.x = Math.max(-10, Math.min(W - 68, at0[0] + (Math.random() - 0.5) * 12)); b.y = Math.max(16, Math.min(H - 44, at0[1] + (Math.random() - 0.5) * 12)); var v = measure().v; if (v < best) { best = v; to = [b.x, b.y]; } }
          b.x = to[0]; b.y = to[1]; paint(); busy = still.matches ? setTimeout(step, 0) : requestAnimationFrame(step);
        })();
      }
      f.bar([button('Push apart', push, 'sf-run'), button('Overlap again', function () { move(82 + Math.random() * 40, 34 + Math.random() * 26); }),
        choice('Circles', ['Show', 'Hide'], 0, function (i) { show = !i; paint(); })]);
      paint();
    });
  };

  // ---- OpenNestCollision: the sheet pressed together -------------------------------------------------------------------
  figures.squeeze = function (figure) {
    return Promise.all([data('squeeze'), data('kit')]).then(function (all) {
      var d = all[0], kit = all[1], f = frame(figure), fr = d.frames, names = [], wide = fr[0].w + 14;
      d.parts.forEach(function (p) { names.push(p[0]); });
      var left = el('div'), right = el('div'), W = 300, H = 170, last = fr[fr.length - 1].n, peak = Math.max.apply(null, fr.map(function (q) { return q.o; }));
      f.stage.classList.add('sf-two'); f.stage.replaceChildren(left, right);
      var lo = Math.min(d.width, fr[fr.length - 1].w) - 3, hi = fr[0].w + 2;
      function x(q) { return 4 + q.n / last * (W - 8); }
      function yw(w) { return 24 + (hi - w) / (hi - lo) * 54; }
      function yo(o) { return 160 - Math.sqrt(o / peak) * 46; }
      function curves(n) {
        var one = '', two = '';
        fr.slice(0, n + 1).forEach(function (q, i) { one += (i ? 'L' : 'M') + f1(x(q)) + ' ' + f1(yw(q.w)); two += (i ? 'L' : 'M') + f1(x(q)) + ' ' + f1(yo(q.o)); });
        return '<svg viewBox="0 0 ' + W + ' ' + H + '" role="img" aria-label="Length of the strip and overlap, round by round"><text class="sf-lab" x="4" y="12" style="font-size:13px">Length of the strip: ' + fr[n].w + '</text>' +
          '<path class="sf-axis" stroke-dasharray="4 3" d="M4 ' + f1(yw(d.width)) + 'H' + (W - 4) + '"/><text class="sf-lab" text-anchor="end" x="' + (W - 4) + '" y="' + f1(yw(d.width) - 4) + '" style="font-size:11px">the sheet, ' + d.width + '</text>' +
          '<path class="sf-curve sf-ink" d="' + one + '"/><text class="sf-lab sf-hotlab" x="4" y="104" style="font-size:13px">Overlap</text><path class="sf-axis" d="M4 160H' + (W - 4) + '"/><path class="sf-curve" d="' + two + '"/><circle class="sf-dot" cx="' + f1(x(fr[n])) + '" cy="' + f1(yo(fr[n].o)) + '" r="3.5"/></svg>';
      }
      function show(n) {
        var q = fr[n], inner = rect(0, 0, d.width, d.height, 'sf-sheet'), items = q.p.map(function (p) {
          var part = kit[names[p[0]]], ring = turn(part.outline, p[1], p[2], p[3]); return { d: loop(ring), b: box(ring) };
        });
        inner += '<path class="sf-nofit" d="M' + q.w + ' -5V' + (d.height + 5) + '"/>' + items.map(function (i) { return path(i.d, 'sf-part'); }).join('') + (q.o > 0 ? overlaps(items) : '');
        left.innerHTML = svg(0, -5, wide, d.height + 5, inner, 'Sixteen parts on a strip that gets shorter'); right.innerHTML = curves(n);
        f.say('Round ' + q.n + ' of ' + last + '. ' + (n === fr.length - 1 ? '<b>The parts fit the sheet.</b> A last slide closes the gaps that are left.'
          : q.o > 0 ? 'The strip was made shorter, so parts <b>overlap</b>. Now they are moved one by one.' : '<b>No overlap left.</b> The strip can be made shorter again.'));
      }
      var steps = player(figure, fr.length - 1, 'Round', function (v) { return fr[v].n; }, function (n) { return fr[n].o > 0 ? 110 : 260; }, show);
      f.bar(steps.nodes); steps.go(6);
    });
  };

  // ---- OpenNestConstructive: the rule for one part ----------------------------------------------------------------------
  figures.greedy = function (figure) {
    return Promise.all([data('greedy'), data('kit')]).then(function (all) {
      var d = all[0], kit = all[1], f = frame(figure), corner = 0, chosen = -1, names = ['lower left', 'lower right', 'upper left', 'upper right'];
      var stage = el('div'), list = el('div'); f.stage.classList.add('sf-two'); f.stage.replaceChildren(stage, list);
      function show(n) {
        var steps = d.corners[corner], inner = rect(0, 0, d.width, d.height, 'sf-sheet'), step = steps[n], up = corner & 2;
        steps.slice(0, n).forEach(function (s, i) { var t = s.tries[0]; if (t) inner += path(shape(kit[s.part], t.x, t.y, t.angle), 'sf-part') + number(turned(kit[s.part], t.x, t.y, t.angle), i + 1); });
        var best = step.tries[0], t = step.tries[chosen] || best, y = up ? d.height - t.far : t.far;
        step.tries.forEach(function (q) { inner += path(loop(turn(kit[step.part].outline, q.x, q.y, q.angle)), 'sf-grey'); });
        inner += path(shape(kit[step.part], t.x, t.y, t.angle), t === best ? 'sf-part sf-now' : 'sf-ghost') + '<path class="sf-nofit" d="M0 ' + f1(y) + 'H' + d.width + '"/>';
        stage.innerHTML = svg(0, 0, d.width, d.height, inner, 'Part ' + (n + 1) + ' at its best place for every angle');
        var H = 24 + step.tries.length * 17, s = '<svg viewBox="0 0 220 ' + H + '" role="group" aria-label="Distance of the far edge for every angle"><text class="sf-lab" x="0" y="11" style="font-size:10px">Reach from the ' + (up ? 'top' : 'bottom') + ' edge at each angle</text>';
        step.tries.forEach(function (q, i) {
          s += '<g class="sf-try-row" data-i="' + i + '" tabindex="0" role="button" aria-label="' + q.angle + ' degrees, reaches ' + Math.round(q.far) + '" style="cursor:pointer"><rect x="0" y="' + (18 + i * 17) + '" width="220" height="16" fill="' + (q === t ? '#fff' : 'transparent') + '"/><text class="sf-lab" x="2" y="' + (30 + i * 17) + '" style="font-size:10px;fill:#1d1d1f">' + q.angle + '°</text>' +
            '<rect x="34" y="' + (21 + i * 17) + '" width="' + f1(q.far / d.height * 150) + '" height="10" fill="' + (i ? '#8b8983' : '#d81b60') + '"/><text class="sf-lab" x="' + f1(38 + q.far / d.height * 150) + '" y="' + (30 + i * 17) + '" style="font-size:10px">' + Math.round(q.far) + '</text></g>';
        });
        list.innerHTML = s + '</svg>';
        f.say(t === best ? '<b>Part ' + (n + 1) + ' of ' + steps.length + '.</b> At ' + t.angle + '° it reaches least far from the ' + (up ? 'top' : 'bottom') + ' edge: ' + Math.round(t.far) + '. This place is taken.'
          : 'At ' + t.angle + '° the part would reach ' + Math.round(t.far) + ' instead of ' + Math.round(best.far) + '.');
      }
      function pick(e) { var g = e.target.closest('.sf-try-row'); if (!g) return; steps.stop(); chosen = +g.getAttribute('data-i'); show(steps.now()); }
      list.addEventListener('click', pick);
      list.addEventListener('keydown', function (e) { if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); pick(e); } });
      var steps = player(figure, d.corners[0].length - 1, 'Part', function (v) { return v + 1; }, 1000, function (n) { chosen = -1; show(n); });
      f.bar(steps.nodes);
      f.bar([choice('Start from the corner', names, 0, function (i) { corner = i; chosen = -1; show(steps.now()); })]);
      steps.go(4);
    });
  };

  // ---- OpenNestConstructive: better and better layouts -------------------------------------------------------------------
  figures.improve = function (figure) {
    return Promise.all([data('improve'), data('kit')]).then(function (all) {
      var d = all[0], kit = all[1], f = frame(figure), most = 0;
      d.layouts.forEach(function (l) { l.p.forEach(function (p) { most = Math.max(most, p[1] + 1); }); });
      f.stage.replaceChildren(el('div'));
      function sheets(l) { var s = {}; l.p.forEach(function (p) { s[p[1]] = 1; }); return Object.keys(s).length; }
      function show(n) {
        var l = d.layouts[n], before = {}, gap = 14, inner = '', moved = 0;
        if (n) d.layouts[n - 1].p.forEach(function (p) { before[p.join()] = 1; });
        for (var k = 0; k < most; k++) inner += rect(k * (d.width + gap), 0, d.width, d.height, 'sf-sheet');
        l.p.forEach(function (p) {
          var fresh = n && !before[p.join()]; if (fresh) moved++;
          inner += path(shape(kit[d.parts[p[0]]], p[2] + p[1] * (d.width + gap), p[3], p[4]), 'sf-part' + (fresh ? ' sf-new' : ''));
        });
        f.stage.firstElementChild.innerHTML = svg(0, 0, most * (d.width + gap) - gap, d.height, inner, 'Layout ' + (n + 1));
        f.say('After <b>' + l.t + ' s</b>: ' + l.p.length + ' of ' + d.requested + ' parts on ' + sheets(l) + (sheets(l) > 1 ? ' sheets' : ' sheet') + (n ? '. Pink parts are new or have moved.' : '. The first sheet of a quick first layout.'));
      }
      var steps = player(figure, d.layouts.length - 1, 'Better layout', function (v) { return (v + 1) + ' / ' + d.layouts.length; }, 1500, show);
      f.bar(steps.nodes); steps.go(d.layouts.length - 1);
    });
  };

  // ---- Spacing: grown outlines that touch --------------------------------------------------------------------------------
  figures.spacing = function (figure) {
    return data('kit').then(function (kit) {
      var f = frame(figure), names = ['bracket', 'clamp', 'gusset'], W = 296, H = 110;
      f.stage.replaceChildren(el('div'));
      function show(s) {
        var inner = rect(0, 0, W, H, 'sf-sheet'), band = '', parts = '', marks = '', x = s, tight = false;
        names.forEach(function (n, i) {
          var b = box(kit[n].outline), y = s - b[1], d = shape(kit[n], x - b[0], y, 0);
          band += '<path d="' + d + '" class="sf-grown" stroke-width="' + s + '"/>'; parts += path(d, 'sf-part');
          if (s > 3) marks += '<path class="sf-gap" d="M' + f1(x - s) + ' ' + (s + 5) + 'H' + f1(x) + '"/>';
          x += b[2] - b[0] + s; if (i === 2 && x > W) tight = true;
        });
        inner += '<path class="sf-edge" fill-rule="evenodd" d="M0 0H' + W + 'V' + H + 'H0ZM' + s / 2 + ' ' + s / 2 + 'V' + (H - s / 2) + 'H' + (W - s / 2) + 'V' + s / 2 + 'Z"/>' + band + parts + marks;
        draw(f.stage.firstElementChild, svg(0, 0, W, H, inner, 'Three parts with a gap of ' + s));
        f.say(s ? 'Spacing <b>' + s + '</b>: every outline grows by ' + s / 2 + ', the sheet shrinks by ' + s / 2 + '. The grown outlines touch, the parts are ' + s + ' apart.' : 'Spacing <b>0</b>: the parts touch each other and the edge of the sheet.');
      }
      f.bar([slider('Spacing', 0, 16, 1, 8, show, null, true)]); show(8);
    });
  };

  // ---- one setting at a time -------------------------------------------------------------------------------------------
  figures.settings = function (figure) {
    return data('settings').then(function (d) {
      var f = frame(figure), solvers = [], now, value = 2, left = el('div'), right = el('div'), W = 300, H = 210;
      d.sweeps.forEach(function (s) { if (solvers.indexOf(s.solver) < 0) solvers.push(s.solver); });
      var lo = Infinity, hi = 0; d.sweeps.forEach(function (s) { s.rows.forEach(function (r) { lo = Math.min(lo, r.u); hi = Math.max(hi, r.u); }); });
      lo = Math.floor(lo * 5) / 5; hi = Math.ceil(hi * 5) / 5;
      f.stage.classList.add('sf-two'); f.stage.replaceChildren(left, right);
      function x(i) { return 56 + i * 52; } function y(u) { return 14 + (hi - u) / (hi - lo) * (H - 52); }
      function rows(i) { return now.rows.filter(function (r) { return r.v === now.values[i]; }); }
      function mean(i, key) { var q = rows(i); return q.reduce(function (a, r) { return a + r[key]; }, 0) / q.length; }
      function show() {
        var s = '<svg viewBox="0 0 ' + W + ' ' + H + '" role="group" aria-label="Sheets used for every value of the setting">', line = '';
        for (var u = lo; u <= hi + 0.01; u += (hi - lo) > 1.3 ? 0.4 : 0.2) s += '<path class="sf-axis" d="M28 ' + f1(y(u)) + 'H' + W + '"/><text class="sf-lab" x="0" y="' + f1(y(u) + 3.5) + '" style="font-size:10px">' + f1(u) + '</text>';
        now.values.forEach(function (v, i) {
          s += '<g class="sf-col" data-i="' + i + '" tabindex="0" role="button" aria-label="' + now.label + ' ' + v + '" style="cursor:pointer"><rect x="' + (x(i) - 25) + '" y="0" width="50" height="' + H + '" fill="' + (i === value ? '#fff' : 'transparent') + '" fill-opacity=".75"/>';
          rows(i).forEach(function (r, k) { s += '<circle cx="' + (x(i) + (k - 1.5) * 5) + '" cy="' + f1(y(r.u)) + '" r="3" fill="' + (r.p ? '#1d1d1f' : '#a5a29b') + '"/>'; });
          s += '<text class="sf-lab" text-anchor="middle" x="' + x(i) + '" y="' + (H - 20) + '" style="font-size:11px;fill:#1d1d1f">' + v + '</text></g>';
          line += (i ? 'L' : 'M') + x(i) + ' ' + f1(y(mean(i, 'u')));
        });
        left.innerHTML = s + '<path class="sf-curve" pointer-events="none" d="' + line + '"/><text class="sf-lab" x="28" y="' + (H - 4) + '" style="font-size:10px">' + now.label + '. Pink line: mean of the sheets used</text></svg>';
        var r = rows(value).filter(function (q) { return q.p; })[0], n = 0, gap = 14, inner = '';
        r.p.forEach(function (p) { n = Math.max(n, p[1] + 1); });
        for (var k = 0; k < n; k++) inner += rect(0, -k * (d.height + gap), d.width, d.height, 'sf-sheet');
        r.p.forEach(function (p) { if (p[1] >= 0) inner += path(shape(d.parts[p[0]], p[2], p[3] - p[1] * (d.height + gap), p[4]), 'sf-part'); });
        right.innerHTML = svg(0, -(n - 1) * (d.height + gap), d.width, d.height, inner, 'Layout with ' + now.label + ' ' + now.values[value]);
        var t = mean(value, 'ms');
        f.say('<b>' + now.label + ' ' + now.values[value] + '</b>: ' + f2(mean(value, 'u')) + ' sheets on average over four jobs, ' + (t < 950 ? Math.round(t / 10) * 10 + ' ms' : f1(t / 1000) + ' s') + ' per layout. The drawing is the job <i>Notched</i> from the run with the dark dot, ' + f2(r.n) + ' sheets.');
      }
      function pick(e) { var g = e.target.closest('.sf-col'); if (g) { value = +g.getAttribute('data-i'); show(); } }
      left.addEventListener('click', pick);
      left.addEventListener('keydown', function (e) { if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); pick(e); left.querySelectorAll('.sf-col')[value].focus(); } });
      var set = el('span');
      function solver(i) {
        var own = d.sweeps.filter(function (s) { return s.solver === solvers[i]; }); now = own[0]; value = 2;
        set.replaceChildren(choice('Setting', own.map(function (s) { return s.label; }), 0, function (k) { now = own[k]; show(); })); show();
      }
      f.bar([choice('Solver', solvers.map(function (s) { return s.replace('OpenNest', '') === '2' ? s : s.replace('OpenNest', ''); }), 0, solver), set]);
      solver(0);
    });
  };

  // ---- three solvers, stored native results ------------------------------------------------------------------------------
  figures.compare = function (figure) {
    return data('compare').then(function (d) {
      var f = frame(figure), hosts = [], names = ['OpenNest2', 'OpenNestCollision', 'OpenNestConstructive'];
      f.stage.classList.add('sf-trio');
      f.stage.replaceChildren.apply(f.stage, names.map(function (n) { var h = el('div'); hosts.push(h); return h; }));
      function show(j) {
        var job = d.jobs[j], runs = names.map(function (n) { return job.runs.filter(function (r) { return r.solver === n; })[0]; });
        var low = Math.min.apply(null, runs.map(function (r) { return r.used; })), most = 0;
        runs.forEach(function (r) { r.p.forEach(function (p) { most = Math.max(most, p[1] + 1); }); });
        runs.forEach(function (r, i) {
          var gap = 14, inner = '';
          for (var k = 0; k < most; k++) if (r.p.some(function (p) { return p[1] === k; })) inner += rect(0, -k * (d.height + gap), d.width, d.height, 'sf-sheet');
          r.p.forEach(function (p) { if (p[1] >= 0) inner += path(shape(job.parts[p[0]], p[2], p[3] - p[1] * (d.height + gap), p[4]), 'sf-part'); });
          hosts[i].innerHTML = '<p class="sf-name"><b>' + r.solver + '</b><br>' + (r.used === low ? '<b class="sf-win">' + f2(r.used) + ' sheets</b>' : f2(r.used) + ' sheets') + '</p>' +
            svg(0, -(most - 1) * (d.height + gap), d.width, d.height, inner, 'Layout of ' + r.solver);
        });
        f.say('<b>' + job.name + '</b>: ' + job.count + ' parts. Their area alone would fill ' + f2(job.area) + ' sheets.');
      }
      f.bar([choice('Parts', d.jobs.map(function (q) { return q.name; }), 0, show)]); show(0);
    });
  };

  // ---- live ------------------------------------------------------------------------------------------------------------
  var LIVE = {
    OpenNest2:            { effort: ['Iterations', 1, 40, 1, 10], rotations: [1, 2, 4, 8, 16], start: 4 },
    OpenNest1:            { effort: ['Iterations', 1, 40, 1, 6], rotations: [1, 2, 4, 8, 16], start: 4 },
    OpenNestCollision:    { effort: ['Iterations', 250, 6000, 250, 2000] },
    OpenNestConstructive: { effort: ['Seconds', 1, 20, 1, 5], rotations: [1, 2, 4, 8, 16], start: 8 }
  };
  var SETS = [
    ['Mixed', { bracket: 5, clamp: 4, frame: 2, gusset: 5, chevron: 3, bar: 3, disc: 6, wedge: 4 }],
    ['Notched', { bracket: 9, clamp: 8, chevron: 7 }],
    ['Straight edges', { bar: 10, frame: 3, gusset: 6, bracket: 4 }]
  ];
  figures.live = function (figure) {
    var solvers = (figure.getAttribute('data-solvers') || 'OpenNest2').split(' '), race = solvers.length > 1;
    if (!window.OpenNestLive || !OpenNestLive.supported()) return Promise.reject(new Error('This browser cannot run the solver.'));
    return data('kit').then(function (kit) {
      var f = frame(figure), W = 300, H = 200, names = Object.keys(kit), copies = Object.assign({}, SETS[0][1]);
      var set = { spacing: solvers[0] === 'OpenNest1' ? 5 : 4, seed: 1, order: false }, running = [], panels, outputs = {};
      f.stage.classList.toggle('sf-three', race);
      panels = solvers.map(function (s) { var cap = el('p', { class: 'sf-cap' }), art = el('div'); f.stage.append(el('div', {}, [cap, art])); return { name: s, cap: cap, art: art, effort: LIVE[s].effort[4], rotations: LIVE[s].start }; });
      var old = f.stage.querySelector('.sf-still'); if (old) old.remove();
      f.stage.querySelectorAll(':scope > svg').forEach(function (s) { s.remove(); });

      function parts() { return names.filter(function (n) { return copies[n] > 0; }).map(function (n) { return { outline: kit[n].outline, holes: kit[n].holes, copies: copies[n], name: n }; }); }
      function picture(panel, list, info) {
        var given = parts(), used = {}, gap = 16;
        list.forEach(function (p) { if (p.sheet >= 0) used[p.sheet] = 1; });
        if (info && info.kind === 'round') {                // the strip: parts reach past the sheet edge while they are pressed
          var wide = Math.max(W, info.width), inner = rect(0, 0, W, H, 'sf-sheet') + '<path class="sf-nofit" d="M' + f1(info.width) + ' 0V' + H + '"/>';
          var items = list.map(function (p) { var part = panel.given[p.part], r = turn(part.outline, p.x, p.y, p.angle); return { d: shape(part, p.x, p.y, p.angle), b: box(r) }; });
          panel.art.innerHTML = svg(0, 0, wide, H, inner + items.map(function (i) { return path(i.d, 'sf-part'); }).join('') + (info.overlap > 0 ? overlaps(items) : ''), panel.name + ' at work');
          return;
        }
        var n = Math.max(1, Object.keys(used).length), order = Object.keys(used).sort(function (a, b) { return a - b; }), columns = race ? 1 : Math.min(n, f.stage.clientWidth < 520 ? 1 : n > 3 ? 3 : n), rows = Math.ceil(n / columns), body = '';
        columns = Math.max(columns, race || f.stage.clientWidth < 520 ? 1 : 2);
        for (var k = 0; k < n; k++) body += rect((k % columns) * (W + gap), -Math.floor(k / columns) * (H + gap), W, H, 'sf-sheet');
        list.forEach(function (p) {
          if (p.sheet < 0) return; var k = order.indexOf(String(p.sheet));
          body += path(shape((panel.given || given)[p.part], p.x + (k % columns) * (W + gap), p.y - Math.floor(k / columns) * (H + gap), p.angle, p.mirrored), 'sf-part');
        });
        var root = draw(panel.art, svg(0, -(rows - 1) * (H + gap), columns * (W + gap) - gap, H, body, panel.name + ': ' + n + ' sheets'));
        root.style.maxHeight = rows * 300 + 'px';
      }
      function title(panel, t) { panel.cap.innerHTML = '<b>' + panel.name + '</b><br><span>' + t + '</span>'; }
      function clear() {
        stopAll();
        panels.forEach(function (p) { p.given = null; picture(p, []); title(p, 'Not nested yet.'); });
        var n = names.reduce(function (s, k) { return s + copies[k]; }, 0);
        f.say(n + ' parts' + (race ? ', the same for all three solvers' : '') + '. Sheets are ' + W + ' x ' + H + '. Press <b>Run</b>: the real solver works on your computer.');
      }
      function stopAll() { running.forEach(function (r) { r.stop(); }); }
      function run() {
        if (running.length) { stopAll(); return; }
        var given = parts(); if (!given.length) { f.say('Add at least one part first.'); return; }
        go.textContent = 'Stop'; var left = panels.length;
        f.say(race ? 'All three work at the same time, each on one processor core.' : 'Working. Stop keeps the best layout so far.');
        panels.forEach(function (panel) {
          panel.given = given; title(panel, 'Loading the solver');
          var o = { spacing: set.spacing, seed: set.seed, inputOrder: set.order }, job = { solver: panel.name, parts: given, sheets: [{ width: W, height: H, copies: 12 }], options: o };
          if (panel.rotations) o.rotations = panel.rotations;
          if (panel.name === 'OpenNestConstructive') job.seconds = panel.effort; else if (panel.name === 'OpenNestCollision') { o.iterations = panel.effort; job.seconds = 90; } else { o.generations = panel.effort; job.seconds = 90; }
          job.onProgress = function (i) {
            if (!figure.isConnected) { r.stop(); return; }
            if (i.placements && (i.kind !== 'candidate' || i.better)) picture(panel, i.placements, i);
            if (i.kind === 'candidate') title(panel, 'Generation ' + (i.generation + 1));
            else if (i.kind === 'round') title(panel, 'Round ' + i.round + (i.overlap > 0 ? ': parts overlap' : ': no overlap'));
            else title(panel, f1(i.milliseconds / 1000) + ' s: a better layout');
          };
          var r = OpenNestLive.nest(job); running.push(r);
          r.then(function (q) {
            var usable = !q.stopped || q.finished;
            if (usable || q.placements.length) picture(panel, q.placements, usable ? null : { kind: 'round', width: W, overlap: 1 });
            var covered = given.reduce(function (s, p, i) { return s + partArea(p) * q.placements.filter(function (x) { return x.part === i && x.sheet >= 0; }).length; }, 0);
            title(panel, !usable ? 'Stopped before the parts were apart. Let it run to the end.'
              : q.placed + ' of ' + q.requested + ' parts on ' + q.sheets + (q.sheets === 1 ? ' sheet' : ' sheets') + ', ' + Math.round(100 * covered / Math.max(1, q.sheets) / W / H) + ' % covered, ' + f1(q.milliseconds / 1000) + ' s' + (q.stopped ? ', stopped' : ''));
            panel.result = q;
          }, function (e) { title(panel, 'Error: ' + e.message.replace(/</g, '&lt;')); }).then(function () {
            running = running.filter(function (x) { return x !== r; });
            if (!--left) { go.textContent = 'Run'; if (!race) f.say('Change something and run it again: more parts, another gap, another seed.'); else f.say('No solver wins every time. Try another set of parts or another seed.'); }
          });
        });
      }
      figure.sfStop = stopAll;

      var go = button('Run', run, 'sf-run'), first = [go];
      if (!race) {
        var p = panels[0], L = LIVE[p.name];
        first.push(slider(L.effort[0], L.effort[1], L.effort[2], L.effort[3], L.effort[4], function (v) { p.effort = v; }));
      }
      first.push(slider('Gap', 0, 12, 1, set.spacing, function (v) { set.spacing = v; }));
      if (!race && L.rotations) first.push(choice('Rotations', L.rotations, L.rotations.indexOf(L.start), function (i) { p.rotations = L.rotations[i]; }));
      first.push(slider('Seed', 1, 20, 1, 1, function (v) { set.seed = v; }));
      if (!race && L.rotations && p.name !== 'OpenNestConstructive') first.push(choice('Order', ['Solver chooses', 'As listed'], 0, function (i) { set.order = !!i; }));
      f.bar(first);
      var tray = el('div', { class: 'sf-tray' });
      function fill() {
        tray.replaceChildren.apply(tray, names.map(function (n) {
          var b = box(kit[n].outline), out = el('output', { text: copies[n] });
          function add(v) { return function () { copies[n] = Math.max(0, Math.min(20, copies[n] + v)); out.textContent = copies[n]; clear(); }; }
          return el('div', { class: 'sf-item' }, [el('div', { style: 'width:100%', html: '<svg viewBox="' + [b[0], b[1], b[2] - b[0], b[3] - b[1]].join(' ') + '" aria-hidden="true"><g transform="matrix(1 0 0 -1 0 ' + (b[1] + b[3]) + ')">' + path(shape(kit[n], 0, 0, 0), 'sf-part') + '</g></svg>' }),
            el('div', {}, [el('button', { type: 'button', 'aria-label': 'One ' + n + ' less', text: '−', onclick: add(-1) }), out, el('button', { type: 'button', 'aria-label': 'One ' + n + ' more', text: '+', onclick: add(1) })])]);
        }));
      }
      f.bar([choice('Parts', SETS.map(function (s) { return s[0]; }), 0, function (i) { names.forEach(function (n) { copies[n] = SETS[i][1][n] || 0; }); fill(); clear(); }), tray]);
      fill(); clear();
    });
  };

  // ---- start ------------------------------------------------------------------------------------------------------------
  function start(figure) {
    if (figure.sfBusy) return; figure.sfBusy = true;
    var make = figures[figure.getAttribute('data-sf')]; if (!make) return;
    make(figure).then(function () { figure.classList.add('sf-ready'); }, function (e) {
      var say = figure.querySelector('.sf-say'); if (say) say.textContent = 'This figure could not start (' + e.message + '). The still picture shows one state of it.';
    });
  }
  function scan() {
    var all = document.querySelectorAll('.sf[data-sf]'); if (!all.length) return;
    if (!('IntersectionObserver' in window)) { all.forEach(start); return; }
    var watch = new IntersectionObserver(function (entries) {
      entries.forEach(function (e) { if (e.isIntersecting) start(e.target); else if (e.target.sfStop && e.target.getAttribute('data-sf') !== 'live') e.target.sfStop(); });
    }, { rootMargin: '300px' });
    all.forEach(function (f) { watch.observe(f); });
  }
  window.OpenNestFigures = { scan: scan, add: function (name, make) { figures[name] = make; }, tools: { data: data, el: el, frame: frame, button: button, choice: choice, slider: slider, player: player, svg: svg, rect: rect, path: path, text: text, draw: draw, f1: f1, turn: turn, shape: shape, box: box, partArea: partArea, still: still } };
})();

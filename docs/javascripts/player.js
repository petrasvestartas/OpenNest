// Interactive Grasshopper examples. The data (docs/assets/players/*.json) comes from tools/gen_players.py: components, wires and
// bounds as they stand in the example file, and layouts of the real solver. No libraries.
(() => {
  'use strict';
  const PINK = '#D81B60', CALM = matchMedia('(prefers-reduced-motion: reduce)');
  const clamp = (x, a, b) => Math.min(b, Math.max(a, x)), lerp = (a, b, t) => a + (b - a) * t;
  const ease = t => t < 0 ? 0 : t > 1 ? 1 : t * t * t * (t * (6 * t - 15) + 10);
  const esc = s => String(s).replace(/[&<>"]/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' })[c]);
  const plain = s => String(s).replace(/<br>/g, ' ').replace(/<[^>]+>/g, '');
  const el = (tag, cls, html) => { const e = document.createElement(tag); if (cls) e.className = cls; if (html != null) e.innerHTML = html; return e; };
  const SVG = 'http://www.w3.org/2000/svg';
  const num = n => Math.round(n).toLocaleString('en').replace(/,/g, ' ');
  const wait = ms => new Promise(r => setTimeout(r, ms));

  // ---- where layouts come from ---------------------------------------------------------------------------------------
  // The only place that knows about stored results. A live solver can replace it:
  //   window.OpenNestPlayer.getLayout = async (data, solve, settings) => layout
  // solve = entry of data.solves; settings = { control id: value }. A layout holds
  //   sh  sheets [shape, x, y]      p  places, flat: shape, x, y, angle in 1e-5 rad, sheet (-1 = not placed)
  //   info, msg {node: text}, panels {node: text}, draw [...], laser {sep, once}
  // x, y is where the middle of the shape comes to lie, in units of data.q.
  const getLayout = (data, solve, settings) => solve.layouts[solve.controls.map(c => c.v.indexOf(settings[c.id])).join('-') || 'x'];

  const ring = r => { let x = r[0], y = r[1], s = `M${x} ${y}`; for (let i = 2; i < r.length; i += 2) s += `l${r[i]} ${r[i + 1]}`; return s; };
  const shapePath = s => s.r.map(r => ring(r) + 'z').join('');
  const turn = (a, b, t) => { const T = 2e5 * Math.PI; let d = (b - a) % T; if (d > T / 2) d -= T; if (d < -T / 2) d += T; return a + d * t; };

  // ---- drawing of the canvas -----------------------------------------------------------------------------------------
  const grip = (x, y) => `<circle class="g" cx="${x}" cy="${y}" r="3.6"/>`;
  const label = (x, y, s, cls = '', more = '') => `<text class="${cls}" x="${x}" y="${y}" ${more}>${esc(s)}</text>`;
  const short = (s, w, k = 5.4) => { s = String(s); const n = Math.floor(w / k); return s.length > n ? s.slice(0, Math.max(1, n - 1)) + '…' : s; };
  const outAt = (n, k = 0) => [n.b[0] + n.b[2], n.out ? n.out[k].y : n.py ?? n.b[1] + n.b[3] / 2];
  const inAt = (n, k = 0) => [n.b[0], n.in ? n.in[k].y : n.py ?? n.b[1] + n.b[3] / 2];
  // The curve of Grasshopper itself (GH_Painter.ConnectionPath). One item: a line of 3; a list: two lines of 1.5, 4 apart; a tree: the same, dashed.
  const curve = ([x1, y1], [x2, y2], kind = 0) => {
    const d = Math.max(Math.abs(x2 - x1) * .5, Math.abs(y2 - y1) * .75); if (!kind) return `M${x1} ${y1}C${x1 + d} ${y1} ${x2 - d} ${y2} ${x2} ${y2}`;
    const p = [], q = [], n = 40;
    for (let i = 0; i <= n; i++) {
      const t = i / n, u = 1 - t, x = u * u * u * x1 + 3 * u * u * t * (x1 + d) + 3 * u * t * t * (x2 - d) + t * t * t * x2, y = u * u * (1 + 2 * t) * y1 + t * t * (3 - 2 * t) * y2;
      let a = u * u * d + 2 * u * t * (x2 - x1 - 2 * d) + t * t * d, b = 2 * u * t * (y2 - y1); const l = Math.hypot(a, b) || 1; a *= 2 / l; b *= 2 / l; p.push(`${(x - b).toFixed(1)} ${(y + a).toFixed(1)}`); q.push(`${(x + b).toFixed(1)} ${(y - a).toFixed(1)}`);
    }
    return `M${p.join('L')}M${q.join('L')}`;
  };
  // Grasshopper 2 (WireShapeDefault.CreateSpline): one plain curve; a list and a tree have a light line inside, drawn on top of it.
  const curve2 = ([x1, y1], [x2, y2]) => { const d = (Math.abs(x2 - x1) + Math.abs(y2 - y1)) * .375; return `M${x1} ${y1}C${x1 + d} ${y1} ${x2 - d} ${y2} ${x2} ${y2}`; };
  // Which Grasshopper a reader wants to see. Kept for all pages.
  let version = 1; try { version = localStorage.getItem('opennest-grasshopper') === '2' ? 2 : 1; } catch { /* no storage: Grasshopper 1 */ }
  // A photo of the component in Grasshopper, in one of its states; ports and rows stay clickable below it.
  const photo = (n, set) => { const x = n.b[0], y = n.b[1], hit = (h, a, b, c, d) => `<rect class="hit" data-h="${h}" x="${a}" y="${b}" width="${c}" height="${d}"/>`; return `<svg class="ph" data-ph="${n.id}"><image href="${set.src}"/></svg><rect class="ring" x="${x - 1.5}" y="${y - 1.5}" width="${n.b[2] + 3}" height="${n.b[3] + 3}" rx="4"/>`
    + (n.k !== 'comp' ? '' : n.in.map((p, k) => hit(`i${n.id}-${k}`, x, p.y - p.h / 2, n.bar - 12 - x, p.h)).join('') + n.out.map((p, k) => hit(`o${n.id}-${k}`, n.bar + 12, p.y - p.h / 2, x + n.b[2] - n.bar - 12, p.h)).join('')) + `<g class="msg" data-m="${n.id}"></g>`; };

  function drawNode(n, icon, set) {
    if (set?.n[n.id]) { if (n.k === 'slider' && set.cut) n.track = [n.b[0] + set.cut[n.id] + 9.7, n.b[0] + n.b[2] - 9.7]; return photo(n, set); }
    const [x, y, w, h] = n.b, cy = y + h / 2, box = (cls, a = x, b = y, c = w, d = h, r = 3) => `<rect class="${cls}" x="${a}" y="${b}" width="${c}" height="${d}" rx="${r}"/>`;
    let s = '';
    if (n.k === 'comp') {
      n.in.forEach(p => s += grip(x, p.y)); n.out.forEach(p => s += grip(x + w, p.y));
      s += box('cap' + (n.hid ? ' hid' : ''));
      n.in.forEach((p, k) => s += `<g data-h="i${n.id}-${k}"><rect class="hit" x="${x}" y="${p.y - p.h / 2}" width="${n.bar - 12 - x}" height="${p.h}"/>${label(n.bar - 16, p.y + 3.6, p.n, 'port', 'text-anchor="end"')}</g>`);
      n.out.forEach((p, k) => s += `<g data-h="o${n.id}-${k}"><rect class="hit" x="${n.bar + 12}" y="${p.y - p.h / 2}" width="${x + w - n.bar - 12}" height="${p.h}"/>${label(n.bar + 16, p.y + 3.6, p.n, 'port')}</g>`);
      const bh = (n.low ?? y + h) - y - 4, by = y + 2 + bh / 2, tile = icon && bh > n.nk.length * 7.6 + 34;
      s += `<rect class="bar" x="${n.bar - 12}" y="${y + 2}" width="24" height="${bh}" rx="2"/>`;
      if (tile) s += `<rect class="tile" x="${n.bar - 10}" y="${y + 4}" width="20" height="20" rx="1.5"/><image href="${icon}" x="${n.bar - 8.5}" y="${y + 5.5}" width="17" height="17"/>`;
      s += label(0, 4.2, n.nk, 'name', `text-anchor="middle" transform="translate(${n.bar} ${by + (tile ? 11 : 0)}) rotate(-90)"`);
      if (n.opt) {
        s += `<g data-h="t${n.id}"><rect class="bar" x="${x + 3}" y="${n.low + 2}" width="${w - 6}" height="16" rx="2"/>${label(x + w / 2, n.low + 13.8, (n.opt.length ? '⌄' : '›') + '  Options', 'light', 'text-anchor="middle"')}</g>`;
        const row = (y + h - n.low - 20) / Math.max(1, n.opt.length);
        n.opt.forEach((o, k) => { const ty = n.low + 19 + row * (k + .5); s += `<g data-h="p${n.id}-${k}"><rect class="hit" x="${x}" y="${ty - row / 2}" width="${w}" height="${row}"/>${label(x + 5, ty + 3.6, o.l, 'port')}<rect class="bar" x="${x + w * .56}" y="${ty - row / 2 + 1}" width="${w * .44 - 4}" height="${row - 2}" rx="2"/><text class="light" data-t="opt${n.id}-${k}" x="${x + w * .78 - 2}" y="${ty + 3.6}" text-anchor="middle">${esc(short(o.v, w * .4))}</text></g>`; });
      }
      s += `<g class="msg" data-m="${n.id}"></g>`;
    } else if (n.k === 'slider') {
      const a = x + Math.min(w * .42, 14 + n.nk.length * 6);
      n.track = [a + 10, x + w - 40];
      s += grip(x + w, cy) + box('cap') + `<path class="cap hid" d="M${a} ${y}H${x + 3}q-3 0 -3 3V${y + h - 3}q0 3 3 3H${a}z"/>` + label((x + a) / 2, cy + 3.6, n.nk, 'port', 'text-anchor="middle"');
      s += `<path class="tick" d="M${n.track[0]} ${cy}H${n.track[1]}"/><path class="knob" data-k="${n.id}" d="M0 -4.5L4.5 0L0 4.5L-4.5 0z"/><text class="port num" data-t="n${n.id}" x="${x + w - 8}" y="${cy + 3.6}" text-anchor="end"></text>`;
    } else if (n.k === 'toggle' || n.k === 'button') {
      const a = x + w * .55;
      s += grip(x + w, cy) + box('cap hid') + label((x + a) / 2, cy + 3.6, n.nk, 'port', 'text-anchor="middle"') + box('bar', a, y + 1.5, w * .45 - 1.5, h - 3, 2) + `<text class="light mono" data-t="n${n.id}" x="${a + w * .22}" y="${cy + 3.8}" text-anchor="middle"></text>`;
    } else if (n.k === 'panel') {
      s += grip(x, cy) + grip(x + w, cy) + box('panel') + `<path class="head" d="M${x + .7} ${y + 14}V${y + 3}q0 -2.3 2.3 -2.3H${x + w - 3}q2.3 0 2.3 2.3V${y + 14}z"/>` + label(x + w / 2, y + 10.8, short(n.nk || 'Panel', w), 'port', 'text-anchor="middle"') + `<g data-p="${n.id}"></g>`;
    } else {
      if (n.wired) s += grip(x, cy);
      s += grip(x + w, cy) + box('cap' + (n.hid ? ' hid' : ''), x, y, w, h, 5) + label(x + w / 2, cy + 3.6, short(n.nk, w), 'port', 'text-anchor="middle"');
    }
    return s;
  }
  function panelRows(n, text) {
    const [x, y, w, h] = n.b, rows = Math.max(1, Math.floor((h - 15) / 13)), all = String(text ?? '').split('\n'), wide = Math.floor((w - 24) / 5.5);
    const lines = all.flatMap((s, i) => s.length <= wide || all.length > 1 ? [[i, short(s, w - 24)]] : (s.match(new RegExp(`.{1,${wide}}(\\s|$)|.{1,${wide}}`, 'g')) || []).map((q, k) => [k ? '' : i, q.trim()]));
    if (h < 28) return `<rect class="paper" x="${x + 1}" y="${y + 1}" width="${w - 2}" height="${h - 2}" rx="2"/>` + label(x + w / 2, y + h / 2 + 3.6, text, 'mono', 'text-anchor="middle"');
    return lines.slice(0, rows).map(([i, s], k) => `<text class="mono dim" x="${x + 5}" y="${y + 25 + k * 13}">${i}</text><text class="mono" x="${x + 20}" y="${y + 25 + k * 13}">${esc(k === rows - 1 && lines.length > rows ? short(s, w - 40) + ' …' : s)}</text>`).join('') + `<path class="tick" d="M${x + 16} ${y + 15}V${y + h - 1}"/>`;
  }

  // ---- one player ----------------------------------------------------------------------------------------------------
  class Player {
    constructor(root, data, base) {
      Object.assign(this, { root, data, base, two: data.gh === 2, curve: data.gh === 2 ? curve2 : curve, step: 0, placed: new Set(), wires: new Set(), run: new Set(), set: {}, shown: {}, playing: false, cam: null, eye: null });
      this.node = Object.fromEntries(data.nodes.map(n => [n.id, n]));
      for (const s of data.solves) for (const c of s.controls) this.set[c.id] = c.v[c.d];
      this.controls = data.solves.flatMap(s => s.controls.map(c => ({ ...c, solve: s })));
      this.build(); this.full(0, true);
    }
    icon(n) { const h = this.data.help[n.nm]; return h?.ic ? `${this.base}icons/${h.ic}.svg` : ''; }

    build() {
      const { root, data } = this; if (data.photo) this.photos = { ...data.photo, src: this.base + data.photo.f }; root.textContent = ''; root.dataset.on = 'yes'; root.style.minHeight = '';
      root.setAttribute('role', 'group'); root.setAttribute('aria-label', `Interactive example: ${data.title}`);
      root.append(this.head = el('div', 'ghp-head', `<p class="ghp-count"></p><p class="ghp-say" aria-live="polite"></p><div class="ghp-seg ghp-part" role="group" aria-label="Example" hidden></div><button type="button" class="ghp-ic ghp-wide" title="Large view" aria-label="Large view"><svg viewBox="0 0 24 24"><path d="M4 9V4h5M15 4h5v5M20 15v5h-5M9 20H4v-5"/></svg></button>`));
      const stage = el('div', 'ghp-stage'); root.append(stage);
      stage.append(this.canvas = el('div', 'ghp-canvas'), this.view = el('div', 'ghp-view'));
      this.canvas.innerHTML = `<svg class="ghp-svg" role="group" aria-label="Grasshopper canvas"><g class="cam"><rect class="grid" x="-3000" y="-3000" width="9000" height="9000"/><g class="groups"></g><g class="wires"></g><g class="nodes"></g><path class="drag" d=""/></g></svg><div class="ghp-over"></div>${data.gh2 ? `<div class="ghp-ver" role="group" aria-label="Version of Grasshopper">${[1, 2].map(v => `<button type="button" data-v="${v}" aria-pressed="${v === (data.gh ?? 1)}">Grasshopper ${v}</button>`).join('')}</div>` : '<p class="ghp-tag">Grasshopper</p>'}<p class="ghp-note" role="status"></p><div class="ghp-zoom"><button type="button" data-z="1" aria-label="Zoom in">+</button><button type="button" data-z="-1" aria-label="Zoom out">−</button><button type="button" data-z="0" aria-label="Show everything"><svg viewBox="0 0 24 24"><path d="M4 9V4h5M15 4h5v5M20 15v5h-5M9 20H4v-5"/></svg></button></div><div class="ghp-card" hidden></div>`;
      this.view.innerHTML = `<svg class="ghp-svg" role="img"><g class="cam"><g class="sheets"></g><g class="drawn"></g><g class="parts"></g><g class="extra"></g><g class="beam"></g></g></svg><button type="button" class="ghp-dot" hidden aria-label="Laser. Drag it along the lines"></button><p class="ghp-tag">Rhino</p><p class="ghp-info" role="status"></p>`;
      root.classList.toggle('g2', this.two); const q = (a, b) => a.querySelector(b);
      q(this.canvas, '.ghp-ver')?.addEventListener('click', e => { const v = +e.target.closest('button')?.dataset.v; if (v && v !== (data.gh ?? 1)) choose(v, root); });
      this.g = { cam: q(this.canvas, '.cam'), groups: q(this.canvas, '.groups'), nodes: q(this.canvas, '.nodes'), wires: q(this.canvas, '.wires') };
      this.v = { svg: q(this.view, 'svg'), cam: q(this.view, '.cam'), sheets: q(this.view, '.sheets'), drawn: q(this.view, '.drawn'), parts: q(this.view, '.parts'), extra: q(this.view, '.extra'), beam: q(this.view, '.beam') }; this.dot = q(this.view, '.ghp-dot');
      this.over = q(this.canvas, '.ghp-over'); this.card = q(this.canvas, '.ghp-card'); this.info = q(this.view, '.ghp-info'); this.say = q(this.head, '.ghp-say'); this.count = q(this.head, '.ghp-count'); this.note = q(this.canvas, '.ghp-note');
      this.g.nodes.innerHTML = data.nodes.map(n => `<g class="n off" data-n="${n.id}" data-h="n${n.id}" tabindex="-1" role="button" aria-label="${esc((n.nk || n.nm) + (n.nk !== n.nm && n.nk ? ', ' + n.nm : ''))}. Read the explanation">${drawNode(n, this.icon(n), this.photos)}</g>`).join('');
      this.g.groups.innerHTML = data.groups.map((g, i) => `<g class="off" data-g="${i}"><rect x="${g.b[0]}" y="${g.b[1]}" width="${g.b[2]}" height="${g.b[3]}" rx="4"/>${g.t ? label(g.b[0] + 6, g.b[1] - 5, g.t, 'gt') : ''}</g>`).join('');
      this.dom = Object.fromEntries([...this.g.nodes.children].map(e => [e.dataset.n, e]));

      this.bar = el('div', 'ghp-bar', `<button type="button" class="ghp-b" data-a="back" aria-label="Back"><svg viewBox="0 0 24 24"><path d="M15 5l-7 7 7 7"/></svg><span>Back</span></button><button type="button" class="ghp-b ghp-main" data-a="next"></button><button type="button" class="ghp-b" data-a="play"></button><ol class="ghp-dots">${data.steps.map((s, i) => `<li><button type="button" data-s="${i}" aria-label="Step ${i + 1}"></button></li>`).join('')}</ol><button type="button" class="ghp-b ghp-quiet" data-a="whole">Show it finished</button>`);
      this.partBox = q(this.head, '.ghp-part'); if (this.parts().length > 1) { this.partBox.hidden = false; this.partBox.innerHTML = this.parts().map((k, j) => `<button type="button" data-j="${j}">${esc(this.partName(j))}</button>`).join(''); this.partBox.addEventListener('click', e => { const t = e.target.closest('button'); if (t) { this.stop(); this.full(+t.dataset.j); } }); }
      this.laser = el('div', 'ghp-laser'); this.laser.hidden = true;
      this.tryBox = el('div', 'ghp-try');
      root.append(this.laser, this.bar, this.tryBox); this.buildTry();
      root.append(el('p', 'ghp-foot', 'Interactive drawing with the real components. ' + data.foot + (data.whole ? ` <a href="${this.base}../../components/files/${data.whole}" download>Whole example</a>` : '')));

      this.bar.addEventListener('click', e => { const b = e.target.closest('button'); if (!b) return; if (b.dataset.s) { this.stop(); return this.go(+b.dataset.s); } const a = b.dataset.a; if (a !== 'play') this.stop(); if (a === 'back') this.go(Math.max(this.range(this.partNo())[0], this.step - 1)); if (a === 'next') this.next(); if (a === 'whole') this.full(this.partNo()); if (a === 'play') this.playing ? this.stop() : this.play(); });
      q(this.head, '.ghp-wide').addEventListener('click', () => this.wide());
      this.canvasInput(); this.viewInput();
      root.addEventListener('keydown', e => { if (e.key === 'Escape' && !this.gone) { if (!this.card.hidden) return this.hideCard(true); if (this.big) this.wide(); } });
      this.size = new ResizeObserver(() => { const w = this.canvas.clientWidth; if (w && w !== this.lastW) { this.lastW = w; this.free = false; this.tall(); this.aim(true); this.fitView(true); } }); this.size.observe(this.canvas); this.size.observe(this.view);
    }

    // ---- state: which components, wires and results exist at a step ----
    step_() { return this.data.steps[this.step]; }
    pending() { return this.step_().w.filter(w => !this.wires.has(w)); }
    toRun() { return (this.step_().run ?? []).filter(k => !this.run.has(k)); }
    // One complete definition: the whole file, or one of the nests that lie side by side in it, with everything it needs.
    parts() { return this.data.apart ?? [0]; }
    partNo() { return Math.max(0, this.parts().findLastIndex(k => k <= this.step)); }
    range(j) { const p = this.parts(); return [p[j], (p[j + 1] ?? this.data.steps.length) - 1]; }
    partName(j) { const [a, z] = this.range(j); return (this.data.solves.find((s, k) => { const i = this.stepOf(k); return i >= a && i <= z; })?.name ?? `Example ${j + 1}`).replace(/^\d+\. /, ''); }
    stepOf(k) { return this.data.solves[k].auto ?? this.data.steps.findIndex(s => (s.run ?? []).includes(k)); }
    scope(j) {
      if ((this.scopes ??= {})[j]) return this.scopes[j]; const { steps, wires } = this.data, [a, z] = this.range(j), mine = steps.slice(a, z + 1), set = new Set(mine.flatMap(s => s.add)); mine.forEach(s => s.w.forEach(w => [0, 2].forEach(k => set.add(wires[w][k]))));
      for (let n = -1; n !== set.size;) { n = set.size; wires.forEach(w => set.has(w[2]) && set.add(w[0])); }
      return this.scopes[j] = set;
    }
    lay(i, done) {   // components, wires and results that exist at step i
      const { steps, wires } = this.data, j = this.partNo(), [a] = this.range(j), set = this.scope(j); this.placed.clear(); this.wires.clear(); this.run.clear();
      steps.forEach((s, k) => { if (k > i) return; s.add.forEach(n => set.has(n) && this.placed.add(n)); if (k < i || done) { s.w.forEach(w => set.has(wires[w][0]) && set.has(wires[w][2]) && this.wires.add(w)); if (k >= a) (s.run ?? []).forEach(r => this.run.add(r)); } });
    }
    say_(count, text, node) { const ic = node && this.icon(node); this.count.innerHTML = `${ic ? `<img src="${ic}" alt="" width="20" height="20">` : ''}<span>${count}</span>`; this.say.innerHTML = text; }
    full(j, first) {   // the finished definition with its result
      this.token = {}; if (this.liveOf || this.liveJob) this.dropLive(); this.whole = true; this.focusRun = null; this.step = this.range(j)[1]; this.free = false; this.lay(this.step, true); this.hideCard(true);
      this.say_('Finished definition', esc(this.data.title)); if (first) this.skipFly = true; this.refresh(); this.aim(true); this.fitView(first); setTimeout(() => { this.skipFly = false; });
    }
    go(i, first) {
      this.token = {}; if (this.liveOf || this.liveJob) this.dropLive(); this.whole = false; this.step = i; this.free = false; this.lay(i);
      this.hideCard(true); if (this.data.apart?.includes(i)) this.focusRun = null; const [a, z] = this.range(this.partNo());
      this.say_(`Step ${i - a + 1} of ${z - a + 1}`, this.step_().say, this.node[this.step_().main]); this.refresh(); this.aim(first); if (first) this.fitView(true);
    }
    refresh() {
      this.data.solves.forEach((s, k) => { if (s.auto != null && this.step >= s.auto && this.placed.has(s.node) && this.ready(k)) this.run.add(k); });
      for (const n of this.data.nodes) { const e = this.dom[n.id], on = this.placed.has(n.id); e.classList.toggle('off', !on); e.setAttribute('tabindex', on ? 0 : -1); e.classList.toggle('new', on && !this.whole && this.step_().add.includes(n.id)); }
      [...this.g.groups.children].forEach((e, i) => e.classList.toggle('off', !this.data.groups[i].m.some(m => this.placed.has(m))));
      const line = (w, cls) => { const [a, ao, b, bi, kind] = this.data.wires[w], p = outAt(this.node[a], ao), q = inAt(this.node[b], bi), ghost = cls.includes('ghost'); return `<g class="${cls} k${kind || 0}" data-h="w${w}" data-w="${w}"><path class="fat" d="${this.curve(p, q)}"/><path class="line" ${ghost ? 'pathLength="1"' : ''} d="${this.curve(p, q, ghost ? 0 : kind)}"/>${this.two && kind && !ghost ? `<path class="core" d="${curve2(p, q)}"/>` : ''}</g>`; };
      const now = this.whole ? [] : this.step_().w;
      this.g.wires.innerHTML = this.data.wires.map((_, w) => this.wires.has(w) ? line(w, now.includes(w) ? 'w now' : 'w') : now.includes(w) ? line(w, 'w ghost') : '').join('');
      this.values(); this.grips(); this.buttons(); this.results();
    }
    values() {
      const by = (n, f) => this.controls.find(c => c.node === n && f(c));
      for (const n of this.data.nodes) {
        const t = this.dom[n.id].querySelector(`[data-t="n${n.id}"]`), c = by(n.id, () => true);
        if (this.photos?.n[n.id]) { this.state(n, c); continue; }
        if (n.k === 'slider') { const v = c ? this.set[c.id] : n.v; t.textContent = v; const [a, b] = n.track, k = clamp((v - n.lo) / (n.hi - n.lo || 1), 0, 1); n.knob = lerp(a, b, k); this.dom[n.id].querySelector('.knob').setAttribute('transform', `translate(${n.knob} ${n.b[1] + n.b[3] / 2})`); }
        if (n.k === 'toggle') { const s = this.data.solves.findIndex(s => s.run === n.id); t.textContent = s >= 0 ? (this.run.has(s) ? 'True' : 'False') : c ? (this.set[c.id] ? 'True' : 'False') : n.v; }
        if (n.k === 'button') t.textContent = '';
        if (n.k === 'panel') { let s = n.v; if (c) s = this.set[c.id]; for (const k of this.run) s = this.layout(k)?.panels?.[n.id] ?? s; this.dom[n.id].querySelector('[data-p]').innerHTML = panelRows(n, s); }
        (n.opt ?? []).forEach((o, k) => { const c = this.controls.find(c => c.opt && c.opt[0] === n.id && c.opt[1] === k); if (c) this.dom[n.id].querySelector(`[data-t="opt${n.id}-${k}"]`).textContent = c.names?.[c.v.indexOf(this.set[c.id])] ?? this.set[c.id]; });
        if (n.k === 'comp') { let m = n.msg; for (const k of this.run) m = this.layout(k)?.msg?.[n.id] ?? m; const g = this.dom[n.id].querySelector('.msg'), [x, y, w, h] = n.b; g.innerHTML = m ? `<path class="bar" d="M${x + 8} ${y + h}H${x + w - 8}V${y + h + 11}q0 3 -3 3H${x + 11}q-3 0 -3 -3z"/>${label(x + w / 2, y + h + 10.5, short(m, w - 14, 5), 'light', 'text-anchor="middle"')}` : ''; }
      }
      this.tryBox.querySelectorAll('button[data-c]').forEach(b => b.setAttribute('aria-checked', String(this.set[b.dataset.c]) === b.dataset.v));
    }
    state(n, c) {   // which photo: the value of a slider or toggle, the text of a panel, the message of a component
      const all = this.photos.n[n.id], on = this.data.solves.findIndex(s => s.run === n.id); let v = n.k === 'comp' ? n.msg ?? '' : n.v;
      if (c) v = this.set[c.id]; if (n.k === 'toggle') v = on >= 0 ? (this.run.has(on) ? 'True' : 'False') : c ? (this.set[c.id] ? 'True' : 'False') : v;
      for (const k of this.run) v = (n.k === 'comp' ? this.layout(k)?.msg?.[n.id] : n.k === 'panel' ? this.layout(k)?.panels?.[n.id] : null) ?? v; if (this.two && n.k === 'comp') v = '';
      const known = all[v] ?? all[''] ?? Object.values(all)[0], [sx, sy, w, h, dx, dy] = known, { z, s } = this.photos, e = this.dom[n.id].querySelector('.ph'), at = (o, m) => Object.entries(m).forEach(([k, x]) => o.setAttribute(k, x));
      at(e, { x: n.b[0] + dx, y: n.b[1] + dy, width: w / z, height: h / z, viewBox: `${sx} ${sy} ${w} ${h}` }); at(e.firstElementChild, { width: s[0], height: s[1] });
      if (n.k === 'slider') { const [a, b] = n.track; n.knob = lerp(a, b, clamp((v - n.lo) / (n.hi - n.lo || 1), 0, 1)); }
    }
    buttons() {
      const b = this.bar.querySelector('[data-a=next]'), p = this.pending().length, r = this.toRun().length, [a, z] = this.range(this.partNo()), last = this.step === z, play = this.bar.querySelector('[data-a=play]');
      this.bar.classList.toggle('whole', !!this.whole); b.hidden = this.playing; b.classList.toggle('ghp-main', !this.whole); play.classList.toggle('ghp-main', !!this.whole);
      b.textContent = this.whole ? 'Build it yourself' : p ? (p > 1 ? `Connect ${p} wires` : 'Connect') : r ? 'Run' : last ? 'Finish' : 'Next';
      const back = this.bar.querySelector('[data-a=back]'); back.hidden = this.whole || this.playing; back.disabled = this.step === a; this.bar.querySelector('[data-a=whole]').hidden = !!this.whole; this.bar.querySelector('.ghp-dots').hidden = !!this.whole || a === z;
      play.innerHTML = this.playing ? '<svg viewBox="0 0 24 24"><path class="f" d="M7 5h4v14H7zM14 5h4v14h-4z"/></svg><span>Pause</span>' : '<svg viewBox="0 0 24 24"><path class="f" d="M8 5l11 7-11 7z"/></svg><span>Play</span>';
      this.bar.querySelectorAll('[data-s]').forEach((d, i) => { d.parentNode.hidden = i < a || i > z; d.className = i < this.step ? 'past' : i === this.step ? 'here' : ''; i === this.step ? d.setAttribute('aria-current', 'step') : d.removeAttribute('aria-current'); });
      this.partBox.querySelectorAll('button').forEach((t, j) => t.setAttribute('aria-pressed', String(j === this.partNo())));
      this.tryBox.querySelectorAll('.ghp-set').forEach(e => { const i = this.stepOf(+e.dataset.k); e.hidden = i < a || i > z; }); this.tryBox.classList.toggle('sleep', !this.run.size); this.tryBox.hidden = !this.controls.some(c => { const i = this.stepOf(this.data.solves.indexOf(c.solve)); return i >= a && i <= z; });
    }

    // ---- connecting ----
    async next() {
      if (this.whole) return this.go(this.range(this.partNo())[0]);
      const token = this.token;
      for (const w of this.pending()) { await this.connect(w, true); if (this.token !== token) return; }
      if (this.justWired) { this.justWired = false; return this.buttons(); }
      if (this.toRun().length) return this.start();
      this.step < this.range(this.partNo())[1] ? this.go(this.step + 1) : this.full(this.partNo());
    }
    async connect(w, show, pace) {
      if (this.wires.has(w)) return;
      this.justWired = !!show;
      if (show && !CALM.matches) {
        const [a, ao, b, bi] = this.data.wires[w], p = outAt(this.node[a], ao), q = inAt(this.node[b], bi), token = this.token, ms = pace ?? (this.pending().length > 4 ? 200 : 400);
        await this.tween(ms, t => { if (this.token === token) this.rubber(p, [lerp(p[0], q[0], t), lerp(p[1], q[1], t)]); }); this.rubber(); if (this.token !== token) return;
      }
      this.wires.add(w); this.refresh();
      if (!this.pending().length && !this.playing) { this.tell(this.toRun().length ? 'Now press Run.' : 'Connected.'); this.aim(); }
      if (!show) this.justWired = false;
    }
    rubber(a, b) { this.canvas.querySelector('.drag').setAttribute('d', a ? this.curve(a, b) : ''); }
    async start(k) {
      for (const r of k === undefined ? this.toRun() : [k]) this.run.add(r);
      this.refresh(); this.tell('');
      if (matchMedia('(max-width: 44em)').matches && !this.playing && !this.big) this.view.scrollIntoView({ block: 'nearest', behavior: CALM.matches ? 'auto' : 'smooth' });
    }
    tell(s) { this.note.textContent = s; clearTimeout(this.noteT); if (s) this.noteT = setTimeout(() => this.note.textContent = '', 2600); }

    grips() {   // buttons over the ends of the wires that are asked for: big enough for a finger, and reachable with Tab
      const old = document.activeElement?.dataset?.key; this.over.textContent = '';
      const add = (key, cls, at, name, go) => { const b = el('button', 'ghp-grip ' + cls); b.type = 'button'; b.at = at; b.dataset.key = key; b.setAttribute('aria-label', name); b.title = name; b.go = go; this.over.append(b); return b; };
      const from = new Map();
      for (const w of this.pending()) {
        const [a, ao, b, bi] = this.data.wires[w], A = this.node[a], B = this.node[b], an = A.out ? `${A.out[ao].n} of ${A.nk}` : A.nk || A.nm, bn = B.in ? `${B.in[bi].n} of ${B.nk}` : B.nk || B.nm;
        if (!from.has(a + '-' + ao)) { from.set(a + '-' + ao, 1); const g = add(`o${a}-${ao}`, 'out', outAt(A, ao), `Drag a wire from ${an}`, () => this.connect(w, true)); g.dataset.out = `${a}-${ao}`; }
        add(`w${w}`, 'in', inAt(B, bi), `Connect ${an} to ${bn}`, () => this.connect(w, true)).dataset.wire = w;
      }
      for (const k of this.toRun()) if (!this.pending().length && this.data.solves[k].run != null) { const n = this.node[this.data.solves[k].run]; add(`r${k}`, 'run', [n.b[0] + n.b[2] * .77, n.b[1] + n.b[3] / 2], 'Set Run to True', () => this.start(k)); }
      this.put(); if (old) [...this.over.children].find(b => b.dataset.key === old)?.focus({ preventScroll: true });
    }
    put() { if (this.cam) for (const b of this.over.children) b.style.transform = `translate(${b.at[0] * this.cam.k + this.cam.x}px,${b.at[1] * this.cam.k + this.cam.y}px)`; }

    // ---- camera of the canvas ----
    look(c) { this.cam = c; this.g.cam.setAttribute('transform', `translate(${c.x} ${c.y}) scale(${c.k})`); this.put(); }
    fit([x0, y0, x1, y1], most = 1.35, pad = 16) { const w = this.canvas.clientWidth, h = this.canvas.clientHeight, top = this.data.gh2 && w < 480 ? 34 : 24, k = Math.min((w - 2 * pad) / (x1 - x0), (h - 2 * pad - top) / (y1 - y0), most); return { k, x: w / 2 - k * (x0 + x1) / 2, y: h / 2 + top / 2 - k * (y0 + y1) / 2 }; }
    graph(j) { const b = [1e9, 1e9, -1e9, -1e9]; for (const i of this.scope(j)) { const n = this.node[i].b; b[0] = Math.min(b[0], n[0] - 6); b[1] = Math.min(b[1], n[1] - 4); b[2] = Math.max(b[2], n[0] + n[2] + 6); b[3] = Math.max(b[3], n[1] + n[3] + 16); } return b; }
    all() { return this.graph(this.partNo()); }
    tall() {   // the canvas is as high as the definition needs at full width
      if (this.big) { this.canvas.style.height = ''; return; } const w = this.canvas.clientWidth, small = w < 480;
      this.canvas.style.height = clamp(Math.max(...this.parts().map((_, j) => { const b = this.graph(j); return Math.min((w - 32) / (b[2] - b[0]), 1.35) * (b[3] - b[1]) + (this.data.gh2 && small ? 70 : 60); })), 260, small ? 340 : 560) + 'px';
    }
    aim(now) { this.near = undefined;   // the whole definition; only when a reader connects by hand and the pins would be too small, the wires that are asked for
      if (!this.canvas.clientWidth) return;
      let to = this.fit(this.all()); const s = this.step_();
      if (to.k < .5 && !this.whole && !this.playing) {
        const b = [1e9, 1e9, -1e9, -1e9], grow = (x, y, l, r, u = 16) => { b[0] = Math.min(b[0], x - l); b[2] = Math.max(b[2], x + r); b[1] = Math.min(b[1], y - u); b[3] = Math.max(b[3], y + u); };
        const box = n => { grow(n.b[0], n.b[1], 6, n.b[2] + 6, 4); grow(n.b[0], n.b[1] + n.b[3], 6, n.b[2] + 6, 16); };
        // first choice: everything this step is about; on a small screen only the ends of the wires with their names
        const about = new Set([...s.add, ...s.w.flatMap(w => [this.data.wires[w][0], this.data.wires[w][2]])]); (s.run ?? []).forEach(r => about.add(this.data.solves[r].node)); if (!about.size && s.main != null) about.add(s.main);
        about.forEach(n => box(this.node[n])); let near = this.fit(b, 1.2);
        if (near.k < (this.canvas.clientWidth < 480 ? .72 : .55)) {
          b.splice(0, 4, 1e9, 1e9, -1e9, -1e9); const ask = s.w.filter(w => !this.wires.has(w));
          for (const w of ask.length ? ask : s.w) { const [a, ao, c, ci] = this.data.wires[w]; grow(...outAt(this.node[a], ao), 74, 12); grow(...inAt(this.node[c], ci), 12, 84); }
          for (const r of this.toRun()) if (!ask.length && this.data.solves[r].run != null) box(this.node[this.data.solves[r].run]);
          if (b[0] > b[2]) box(this.node[s.main ?? s.add[0]]); near = this.fit(b, 1.2);
        }
        if (near.k > to.k) to = near;
      }
      this.move(to, now);
    }
    move(to, now) {
      const a = this.cam; if (now || !a || CALM.matches) return this.look(to);
      if (Math.abs(a.k - to.k) + Math.abs(a.x - to.x) + Math.abs(a.y - to.y) < 1) return;
      const job = this.moving = {}; this.tween(500, t => { if (this.moving === job) this.look({ k: lerp(a.k, to.k, t), x: lerp(a.x, to.x, t), y: lerp(a.y, to.y, t) }); });
    }
    tween(ms, f) { return new Promise(done => { const t0 = performance.now(); const tick = t => { const u = clamp((t - t0) / ms, 0, 1); f(ease(u)); u < 1 && this.root.isConnected ? requestAnimationFrame(tick) : done(); }; requestAnimationFrame(tick); }); }
    zoom(f, x = this.canvas.clientWidth / 2, y = this.canvas.clientHeight / 2) { const c = this.cam, k = clamp(c.k * f, .25, 3); this.moving = null; this.free = true; this.look({ k, x: x - (x - c.x) * k / c.k, y: y - (y - c.y) * k / c.k }); }

    canvasInput() {
      const box = this.canvas, pts = new Map(), at = e => { const r = box.getBoundingClientRect(); return [e.clientX - r.left, e.clientY - r.top]; };
      const world = p => [(p[0] - this.cam.x) / this.cam.k, (p[1] - this.cam.y) / this.cam.k];
      let pull = null, slide = null, pan = null, moved = 0;
      // wires: from the output to the input, or the other way round
      this.over.addEventListener('pointerdown', e => {
        let b = e.target.closest('.ghp-grip'); if (!b || b.classList.contains('run')) return; e.preventDefault();
        const far = g => { const r = g.getBoundingClientRect(); return Math.hypot(r.x + r.width / 2 - e.clientX, r.y + r.height / 2 - e.clientY); };   // the areas for the finger overlap: the nearest pin counts
        b = [...this.over.children].reduce((m, g) => far(g) < far(m) ? g : m, b); b.focus({ preventScroll: true }); this.hideCard(true); this.stop();
        pull = { b, ends: b.dataset.out ? this.pending().filter(w => this.data.wires[w].slice(0, 2).join('-') === b.dataset.out) : [+b.dataset.wire], out: !!b.dataset.out, id: e.pointerId, far: 0 }; box.setPointerCapture(e.pointerId); box.classList.add('pulling');
      });
      box.addEventListener('pointermove', e => {
        const p = at(e);
        if (pull && e.pointerId === pull.id) {
          const w = world(p), t = this.target(pull, p, e.pointerType), a = pull.b.at, end = t ? t.at : w; pull.far = Math.max(pull.far, Math.hypot(p[0] - a[0] * this.cam.k - this.cam.x, p[1] - a[1] * this.cam.k - this.cam.y));
          pull.out ? this.rubber(a, end) : this.rubber(end, a); [...this.over.children].forEach(g => g.classList.toggle('near', !!t && g.dataset.wire == t.w && pull.out)); return;
        }
        if (slide) return this.slide(slide, world(p)[0]);
        if (!pts.has(e.pointerId)) return; const was = pts.get(e.pointerId); pts.set(e.pointerId, p);
        if (pts.size === 2) { const [a, b] = [...pts.values()], o = [...pts.entries()].map(([i, q]) => i === e.pointerId ? was : q), d = Math.hypot(a[0] - b[0], a[1] - b[1]), d0 = Math.hypot(o[0][0] - o[1][0], o[0][1] - o[1][1]); this.zoom(d / (d0 || d), (a[0] + b[0]) / 2, (a[1] + b[1]) / 2); this.look({ ...this.cam, x: this.cam.x + ((a[0] + b[0]) - (o[0][0] + o[1][0])) / 2, y: this.cam.y + ((a[1] + b[1]) - (o[0][1] + o[1][1])) / 2 }); moved = 99; return; }
        moved += Math.abs(p[0] - was[0]) + Math.abs(p[1] - was[1]); if (moved > 5) { this.moving = null; this.free = true; this.look({ ...this.cam, x: this.cam.x + p[0] - was[0], y: this.cam.y + p[1] - was[1] }); }
      });
      const up = e => {
        if (pull && e.pointerId === pull.id) {
          const p = at(e), t = e.type === 'pointerup' && this.target(pull, p, e.pointerType), job = pull; pull = null; if (job.far > 5) { moved = 99; setTimeout(() => moved = 0, 60); } box.classList.remove('pulling'); this.rubber();
          if (t) this.connect(t.w); else if (e.type === 'pointerup' && job.far > 20) { const [a, ao, b, bi] = this.data.wires[job.ends[0]], B = this.node[b], A = this.node[a]; this.tell(job.out ? `Drop it on ${B.in ? B.in[bi].n + ' of ' : ''}${B.nk || B.nm}, the pink ring.` : `Drop it on ${A.out ? A.out[ao].n + ' of ' : ''}${A.nk || A.nm}.`); [...this.over.children].forEach(g => g.classList.remove('near')); } else if (e.type === 'pointerup') this.tell(job.out ? 'Hold it and drag to the other pink ring.' : 'Hold it and drag to the output.');
          return;
        }
        slide = null; pts.delete(e.pointerId); pan = null; setTimeout(() => moved = 0);
      };
      box.addEventListener('pointerup', up); box.addEventListener('pointercancel', up);
      box.addEventListener('pointerdown', e => {
        if (pull || e.target.closest('.ghp-card, .ghp-zoom, .ghp-ver, .ghp-grip')) return; moved = 0;
        const n = e.target.closest('[data-n]'), nd = n && this.node[n.dataset.n]; if (nd?.k === 'slider' && this.controls.some(c => c.node === nd.id) && world(at(e))[0] > nd.track[0] - 8) { slide = nd; box.setPointerCapture(e.pointerId); this.slide(nd, world(at(e))[0]); return; }
        pts.set(e.pointerId, at(e)); if (e.pointerType === 'mouse') box.setPointerCapture(e.pointerId);
      });
      // Touch: Run answers when the finger lifts. After a dragged wire some browsers send no click for the next tap; if one comes, it is ignored.
      this.over.addEventListener('pointerup', e => { const b = e.target.closest('.ghp-grip.run'); if (!b || e.pointerType === 'mouse') return; this.tapped = e.timeStamp; this.stop(); b.go(); });
      this.over.addEventListener('click', e => { const b = e.target.closest('.ghp-grip'); if (b && (e.detail === 0 || b.classList.contains('run'))) { this.stop(); b.go(); } });
      box.addEventListener('wheel', e => { if (!e.ctrlKey && !e.metaKey && !this.big) return; e.preventDefault(); this.zoom(Math.exp(-e.deltaY * (e.ctrlKey ? .01 : .0015)), ...at(e)); }, { passive: false });
      box.querySelector('.ghp-zoom').addEventListener('click', e => { const z = e.target.closest('button')?.dataset.z; if (z === '0') { this.free = false; this.move(this.fit(this.all())); } else if (z) this.zoom(z > 0 ? 1.3 : 1 / 1.3); });
      // explanations
      const find = t => t.closest?.('[data-h]')?.dataset.h;
      box.addEventListener('pointerover', e => { if (e.pointerType !== 'mouse' || pull || slide || this.pinned) return; const h = find(e.target); h ? this.showCard(h, at(e)) : e.target.closest('.ghp-card') || this.hideCard(); });
      box.addEventListener('pointerleave', () => { if (!this.pinned) this.hideCard(); });
      box.addEventListener('click', e => {
        if (e.target.closest('.ghp-card, .ghp-zoom, .ghp-ver, .ghp-grip') || moved > 5 || e.timeStamp - this.tapped < 700) return; const p = at(e), under = document.elementsFromPoint(e.clientX, e.clientY).find(x => find(x)), h = under && find(under), n = under?.closest('[data-n]')?.dataset.n;
        if (n) { const nd = this.node[n], s = this.data.solves.findIndex(s => s.run === nd.id), c = this.controls.find(c => c.node === nd.id && nd.k === 'toggle'); if (s >= 0 && this.placed.has(nd.id) && this.ready(s) && p[0] > nd.b[0] * this.cam.k + this.cam.x + nd.b[2] * this.cam.k * .55) { this.stop(); this.run.has(s) ? (this.run.delete(s), this.refresh()) : this.start(s); return; } if (c && this.run.size) return this.change(c.id, c.v[(c.v.indexOf(this.set[c.id]) + 1) % c.v.length]); if (nd.k === 'slider' && this.controls.some(c => c.node === nd.id) && world(p)[0] > nd.track[0] - 8) return; }
        // small screen: the first tap brings a component near, the next one explains it, a tap beside it goes back
        if (box.clientWidth < 480 && this.whole && this.near !== n) { this.hideCard(true); this.near = n; if (n) { const b = this.node[n].b; this.free = true; this.move(this.fit([b[0] - 8, b[1] - 6, b[0] + b[2] + 8, b[1] + b[3] + 18], 2)); } else { this.free = false; this.move(this.fit(this.all())); } return; }
        h ? this.showCard(h, p, true) : this.hideCard(true);
      });
      this.g.nodes.addEventListener('keydown', e => {
        const n = this.node[e.target.dataset?.n]; if (!n) return; const list = ['n' + n.id, ...(n.in ?? []).map((_, k) => `i${n.id}-${k}`), ...(n.out ?? []).map((_, k) => `o${n.id}-${k}`), ...(n.opt ?? []).map((_, k) => `p${n.id}-${k}`)], i = list.indexOf(this.cardOf), p = [(n.b[0] + n.b[2]) * this.cam.k + this.cam.x, n.b[1] * this.cam.k + this.cam.y];
        if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); this.showCard(list[0], p, true); } else if (e.key === 'ArrowDown' || e.key === 'ArrowUp') { e.preventDefault(); this.showCard(list[(i + (e.key === 'ArrowDown' ? 1 : list.length - 1) + (i < 0 && e.key === 'ArrowUp' ? 1 : 0)) % list.length], p, true); }
        const c = n.k === 'slider' && this.controls.find(c => c.node === n.id); if (c && (e.key === 'ArrowLeft' || e.key === 'ArrowRight')) { e.preventDefault(); this.change(c.id, c.v[clamp(c.v.indexOf(this.set[c.id]) + (e.key === 'ArrowRight' ? 1 : -1), 0, c.v.length - 1)]); }
      });
    }
    ready(s) { const n = this.data.solves[s].node; return this.data.wires.every((w, i) => w[2] !== n || this.wires.has(i)); }
    target(pull, p, type) { let best = null, d = type === 'mouse' ? 24 : 36; for (const w of pull.ends) { const [a, ao, b, bi] = this.data.wires[w], q = pull.out ? inAt(this.node[b], bi) : outAt(this.node[a], ao), r = Math.hypot(q[0] * this.cam.k + this.cam.x - p[0], q[1] * this.cam.k + this.cam.y - p[1]); if (r < d) { d = r; best = { w, at: q }; } } return best; }
    slide(n, x) { const c = this.controls.find(c => c.node === n.id), v = n.lo + (n.hi - n.lo) * clamp((x - n.track[0]) / (n.track[1] - n.track[0]), 0, 1), near = c.v.reduce((a, b) => Math.abs(b - v) < Math.abs(a - v) ? b : a); if (near !== this.set[c.id]) this.change(c.id, near); }

    // ---- explanations, taken from the tables of the pages ----
    explain(h) {
      const m = h.match(/^(\w)(\d+)(?:-(\d+))?$/), k = +m[2], j = +m[3], H = n => this.data.help[n.nm] ?? {}, more = u => u ? `<a href="${esc(u)}">Open the page</a>` : '';
      if (m[1] === 'w') { const [a, ao, b, bi] = this.data.wires[k], A = this.node[a], B = this.node[b], t = B.in ? H(B).in?.[B.in[bi].h2 ?? B.in[bi].n] : null; return [`${A.out ? A.out[ao].n + ' of ' + A.nk : A.nk || A.nm} → ${B.in ? B.in[bi].n + ' of ' + B.nk : B.nk || B.nm}`, 'wire', this.data.why?.[k] ?? t?.[1] ?? B.in?.[bi].d ?? 'Shows the values.', '', '']; }
      const n = this.node[k], x = H(n), ic = this.icon(n);
      if (m[1] === 'n') { const c = this.controls.find(c => c.node === n.id); return [n.nm, n.nk && n.nk !== n.nm ? `“${n.nk}”` : '', (this.data.about?.[k] ?? x.d ?? esc(n.d)) + (c ? '<br>Drag it to change the value.' : n.k === 'slider' ? '<br>This value is fixed in the player.' : ''), ic, more(x.u)]; }
      if (m[1] === 't') return ['Options', 'of ' + n.nk, 'Click the bar in Grasshopper to open them.', ic, more(x.u)];
      if (m[1] === 'p') { const o = n.opt[j], t = x.opt?.[o.l], v = this.dom[k].querySelector(`[data-t="opt${k}-${j}"]`).textContent; return [o.l, `option of ${n.nk} · now ${esc(v)}`, t?.[1] ?? '', ic, more(x.u)]; }
      const p = (m[1] === 'i' ? n.in : n.out)[j], t = (m[1] === 'i' ? x.in : x.out)?.[p.h2 ?? p.n], wired = m[1] === 'i' && this.data.wires.some((w, i) => w[2] === k && w[3] === j && this.wires.has(i)), c = this.controls.find(c => c.in && c.in[0] === k && c.in[1] === j), v = c ? (c.names?.[c.v.indexOf(this.set[c.id])] ?? this.set[c.id]) : p.v;
      return [p.n, `${m[1] === 'i' ? 'input' : 'output'} of ${n.nk}${m[1] === 'i' ? wired && !c ? ' · connected' : v != null && v !== '' ? ` · now ${esc(v)}` : ' · empty' : ''}`, t?.[1] ?? esc(p.d), ic, more(x.u)];
    }
    showCard(h, p, pin) {
      if (!pin && this.cardOf === h) return; const [t, sub, text, ic, link] = this.explain(h), c = this.card; this.cardOf = h; this.pinned = !!pin;
      c.innerHTML = `${pin ? '<button type="button" class="ghp-x" aria-label="Close">×</button>' : ''}<h5>${ic ? `<img src="${ic}" alt="" width="18" height="18">` : ''}<span>${esc(t)}</span></h5>${sub ? `<p class="sub">${sub}</p>` : ''}<div class="txt">${text}</div>${pin ? link : '<p class="sub">Click to keep this open.</p>'}`;
      c.classList.toggle('pin', !!pin); c.hidden = false; c.scrollTop = 0; c.querySelector('.ghp-x')?.addEventListener('click', () => this.hideCard(true));
      const W = this.canvas.clientWidth, H = this.canvas.clientHeight; if (W < 480) { c.style.left = '8px'; c.style.top = ''; } else { c.style.left = clamp(p[0] + 18 + c.offsetWidth > W ? p[0] - c.offsetWidth - 18 : p[0] + 18, 6, W - c.offsetWidth - 6) + 'px'; c.style.top = clamp(p[1] - 20, 6, Math.max(6, H - c.offsetHeight - 6)) + 'px'; }
      this.root.querySelectorAll('.lit').forEach(e => e.classList.remove('lit')); this.canvas.querySelector(`[data-h="${h}"]`)?.classList.add('lit');
    }
    hideCard(all) { if (this.pinned && !all) return; this.pinned = false; this.cardOf = null; this.card.hidden = true; this.root.querySelectorAll('.lit').forEach(e => e.classList.remove('lit')); }

    // ---- values the reader can change ----
    buildTry() {
      const h = this.data.solves.length > 1 && this.data.solves.filter(s => s.controls.length).length > 1; if (!this.controls.length) { this.tryBox.hidden = true; return; }
      const live = this.data.solves.some(s => s.live) && window.OpenNestLive?.supported();
      this.tryBox.innerHTML = '<p class="ghp-tryt">Change a value</p>' + this.data.solves.map((s, k) => s.controls.length ? `<div class="ghp-set" data-k="${k}">${h && !this.data.apart ? `<p class="sub">${esc(s.name ?? '')}</p>` : ''}${s.controls.map(c => `<div class="ghp-c"><span id="${this.data.id}-${c.id}">${esc(c.l)}</span><div role="radiogroup" aria-labelledby="${this.data.id}-${c.id}">${c.v.map((v, i) => `<button type="button" role="radio" data-c="${c.id}" data-v="${v}" aria-checked="false">${esc(c.names?.[i] ?? v)}</button>`).join('')}</div>${c.h ? `<small>${c.h}</small>` : ''}</div>`).join('')}</div>` : '').join('') + (live ? '<div class="ghp-live"><button type="button" class="ghp-b" data-live="1">Solve in the browser, new seed</button><p role="status"></p></div>' : '');
      this.tryBox.querySelector('[data-live]')?.addEventListener('click', () => this.solveLive()); this.liveNote();
      this.tryBox.addEventListener('click', e => { const b = e.target.closest('button[data-c]'); if (!b) return; const c = this.controls.find(c => c.id === b.dataset.c); this.change(c.id, c.v.find(v => String(v) === b.dataset.v)); });
      this.tryBox.addEventListener('keydown', e => { const d = { ArrowRight: 1, ArrowDown: 1, ArrowLeft: -1, ArrowUp: -1 }[e.key], b = e.target.closest('button[data-c]'); if (!d || !b) return; e.preventDefault(); const s = [...b.parentNode.children], n = s[(s.indexOf(b) + d + s.length) % s.length]; n.focus(); n.click(); });
    }
    liveNote(t) { const p = this.tryBox.querySelector('.ghp-live p'); if (p) p.textContent = t ?? 'On screen: stored result'; }
    // The same engine in the browser (opennest_live.js), with the values now chosen and the next seed.
    solveLive() {
      const runs = [...this.run], k = this.focusRun != null && this.run.has(this.focusRun) ? this.focusRun : runs.at(-1) ?? 0, s = this.data.solves[k], j = s.live; if (!j) return; this.stop();
      if (!this.run.has(k)) this.change(s.controls[0].id, this.set[s.controls[0].id]);
      this.liveJob?.stop(); const { data } = this, q = data.q, value = v => typeof v === 'string' && v[0] === '$' ? this.set[v.slice(1).split('*')[0]] * (+v.split('*')[1] || 1) : v, pts = r => { let x = r[0], y = r[1]; const p = [[x * q, y * q]]; for (let i = 2; i < r.length; i += 2) p.push([(x += r[i]) * q, (y += r[i + 1]) * q]); return p; }, item = i => { const [o, ...h] = data.shapes[i].r.map(pts); return { outline: o, holes: h }; };
      const n = Math.max(1, value(j.count)), base = s.layouts[s.controls.map(c => c.v.indexOf(this.set[c.id])).join('-') || 'x'], from = j.sheets.slice(0, n); this.seed = (this.seed ?? j.options.seed ?? 30) + 1;
      const options = Object.fromEntries(Object.entries(j.options).map(([a, b]) => [a, value(b)])); options.seed = this.seed; const t0 = performance.now(), b = this.tryBox.querySelector('[data-live]'), key = JSON.stringify(s.controls.map(c => this.set[c.id]));
      this.liveNote('The solver runs in your browser …'); b.disabled = true;
      const put = (list, end) => { const p = list.flatMap(o => { const [i] = j.parts[o.part], S = from[o.sheet]; return S ? [i, Math.round(S[1] + o.x / q), Math.round(S[2] + o.y / q), Math.round(o.angle * Math.PI / 180 * 1e5), o.sheet] : [i, ...data.shapes[i].c, 0, -1]; }), used = new Set(list.map(o => o.sheet).filter(x => x >= 0)), on = list.filter(o => o.sheet >= 0).length, left = list.length - on; this.liveOf = { k, key, l: { sh: base.sh.length < from.length ? from.slice(0, Math.max(base.sh.length, ...[...used].map(x => x + 1))) : base.sh, p, info: `${on} parts on ${used.size} ${used.size === 1 ? 'sheet' : 'sheets'}${left ? `, ${left} did not fit` : ''}` } }; this.skipFly = !end; this.results(); this.skipFly = false; };
      const run = this.liveJob = window.OpenNestLive.nest({ solver: j.solver, parts: j.parts.map(([i, c, l]) => ({ ...item(i), copies: value(c), rotations: value(l) || 0 })), sheets: from.map(([i]) => ({ ...item(i), copies: 1 })), options, seconds: j.seconds ?? 6 });
      run.then(r => { if (this.liveJob !== run) return; this.liveJob = null; b.disabled = false; put(r.placements, true); this.liveNote(`On screen: solved in your browser in ${((performance.now() - t0) / 1000).toFixed(1)} s, seed ${this.seed}`); }, () => { if (this.liveJob !== run) return; this.liveJob = null; b.disabled = false; this.liveNote('The solver could not run in this browser. On screen: stored result.'); });
    }
    dropLive() { if (this.liveJob) { this.liveJob.stop(); this.liveJob = null; const b = this.tryBox.querySelector('[data-live]'); if (b) b.disabled = false; } this.liveOf = null; this.liveNote(); }
    change(id, v) {
      this.stop(); this.dropLive(); this.set[id] = v; const c = this.controls.find(c => c.id === id), k = this.data.solves.indexOf(c.solve);
      if (!this.run.has(k)) this.full(this.parts().findLastIndex(a => a <= this.stepOf(k)));
      this.focusRun = k; this.refresh();
    }
    async play() {   // builds the definition in about seven seconds; the camera stands still
      this.playing = true; this.free = false; if (this.whole) this.go(this.range(this.partNo())[0]); this.refresh(); this.aim(); const me = this.playToken = {}, [a, z] = this.range(this.partNo());
      const on = () => this.playToken === me && this.root.isConnected, steps = this.data.steps.slice(a, z + 1), runs = steps.filter(s => s.run?.length).length, unit = clamp((6600 - 1500 * runs) / (steps.length * 2 + steps.reduce((n, s) => n + s.w.length, 0)), 60, 480);
      while (on()) {
        await wait(unit * 1.4); if (!on()) return; const token = this.token;
        for (const w of this.pending()) { await this.connect(w, true, unit * .9); if (!on() || this.token !== token) return; } this.justWired = false;
        if (this.toRun().length) { await wait(200); if (!on()) return; this.start(); await wait(1300); if (!on()) return; } else await wait(unit * .6);
        if (!on()) return; if (this.step === z) { this.stop(); this.full(this.partNo()); return; } this.go(this.step + 1);
      }
    }
    stop() { if (!this.playing) return; this.playing = false; this.playToken = null; this.buttons(); }

    // Files with several nests side by side (data.apart) show one at a time.
    part() { return this.data.apart?.findLast(k => k <= this.step) ?? 0; }
    now() { const { solves, steps, apart } = this.data; if (this.focusRun != null && this.run.has(this.focusRun)) return this.focusRun; return Math.max(-1, ...[...this.run].filter(k => !apart || this.stepOf(k) >= this.part())); }
    seen(k) { return this.run.has(k) && (!this.data.apart || k === this.now()); }
    about() {   // with nests side by side: the inputs of the one the steps are at
      const { data } = this; if (!data.apart) return null; const part = this.part(), next = data.apart.find(k => k > part) ?? 1e9, set = new Set(data.steps.slice(part, this.step + 1).flatMap(s => s.add));
      data.solves.forEach((s, k) => { const i = s.auto ?? data.steps.findIndex(t => (t.run ?? []).includes(k)); if (i >= part && i < next) [...(s.uses ?? []), ...(s.from ?? [])].forEach(n => set.add(n)); }); return set;
    }

    // ---- result: parts go from where they were drawn to their places ----
    layout(k) { return this.shown[k]; }
    async results() {
      const { data } = this, job = this.resultJob = {}, now = {};
      for (const [k, s] of data.solves.entries()) {
        const mine = Object.fromEntries(s.controls.map(c => [c.id, this.set[c.id]])), got = window.OpenNestPlayer.getLayout(data, s, mine);
        now[k] = got?.then ? await got : got; if (this.liveOf?.k === k) now[k] = this.liveOf.l; if (this.resultJob !== job) return;
      }
      const same = k => this.shown[k] === now[k], changed = data.solves.some((_, k) => !same(k)); this.shown = now; if (changed) this.values();
      const wiredIn = n => data.wires.some((w, i) => w[2] === n && this.wires.has(i)), q = data.q;
      let sheetOn = data.solves.map((s, k) => s.sheets == null ? this.run.has(k) : wiredIn(s.sheets) || this.run.has(k));
      this.sheetOn = sheetOn = sheetOn.map((on, k) => on && (!data.apart || (this.now() < 0 ? this.part() === 0 : this.seen(k))));
      this.v.sheets.innerHTML = data.solves.map((s, k) => sheetOn[k] ? now[k].sh.map(([i, x, y]) => `<path class="sheet" transform="translate(${x} ${y})" d="${data.shapes[i].d ??= shapePath(data.shapes[i])}"/>`).join('') : '').join('');
      const busy = new Set(); data.solves.forEach((s, k) => { if (this.seen(k)) (s.uses ?? []).forEach(n => busy.add(n)); if (sheetOn[k]) (s.from ?? []).forEach(n => busy.add(n)); });
      const here = this.about();
      this.v.drawn.innerHTML = data.inputs.filter(d => this.placed.has(d.n) && (!here || here.has(d.n))).map(d => d.s.map(i => { const s = data.shapes[i]; return `<path class="${d.role}${busy.has(d.n) ? ' used' : ''}" transform="translate(${s.c})" d="${s.d ??= shapePath(s)}"/>`; }).join('')).join('');
      // moving parts
      const want = data.solves.map((_, k) => this.seen(k) ? now[k].p : null), key = want.map((p, k) => p ? k + JSON.stringify(this.set) + (this.liveOf?.k === k ? 'live' + this.seed : '') : '').join('|');
      if (key !== this.poseKey) { this.poseKey = key; this.fly(want); }
      const text = data.solves.map((_, k) => this.seen(k) && now[k].info).filter(Boolean); this.info.innerHTML = this.focusRun != null && this.run.has(this.focusRun) ? now[this.focusRun].info ?? '' : text.at(-1) ?? '';
      this.v.svg.setAttribute('aria-label', text.length ? `Result: ${plain(text.join('. '))}` : 'Rhino: the geometry of the placed components');
      this.fitView(!this.eye); this.laserUI();
    }
    noneFits(p) { for (let i = 4; i < p.length; i += 5) if (p[i] >= 0) return false; return true; }   // parts that did not fit are only drawn if nothing else is
    fly(want) {
      const { data, v } = this, old = this.flying ?? [], list = [];
      want.forEach((p, k) => { if (!p) return; const nth = {}, all = this.noneFits(p); for (let i = 0; i < p.length; i += 5) { if (!all && p[i + 4] < 0) continue; const id = `${k}:${p[i]}:${nth[p[i]] = (nth[p[i]] ?? -1) + 1}`, c = data.shapes[p[i]].c, was = old.find(o => o.id === id); list.push({ id, s: p[i], from: was ? was.now.slice() : [...c, 0], to: [p[i + 1], p[i + 2], p[i + 3]], fresh: !was, out: p[i + 4] < 0 }); } });
      this.flying = list; v.parts.innerHTML = list.map(o => { const s = data.shapes[o.s]; return `<g class="part${o.out ? ' left' : ''}"><path d="${s.d ??= shapePath(s)}"/>${s.m ? `<path class="mark" d="${s.md ??= s.m.map(r => ring(r)).join('')}"/>` : ''}${s.t ? `<text transform="translate(${s.t[2] ?? 0} ${s.t[3] ?? 0}) scale(1 -1)" y="${s.t[1] * .35}" font-size="${s.t[1]}">${esc(s.t[0])}</text>` : ''}</g>`; }).join('');
      const e = [...v.parts.children], set = (o, i, t) => { o.now = [lerp(o.from[0], o.to[0], t), lerp(o.from[1], o.to[1], t), turn(o.from[2], o.to[2], t)]; e[i].setAttribute('transform', `translate(${o.now[0].toFixed(1)} ${o.now[1].toFixed(1)}) rotate(${(o.now[2] / 1e5 * 180 / Math.PI).toFixed(3)})`); };
      const extra = () => this.extra(); v.extra.innerHTML = '';
      if (CALM.matches || !list.length || this.skipFly) { list.forEach((o, i) => set(o, i, 1)); return extra(); }
      const fresh = list.some(o => o.fresh), n = list.length, one = fresh && !this.playing ? 900 : 700, spread = fresh ? Math.min(this.playing ? 500 : 2200, 60 * n) : 0, t0 = performance.now(), job = this.flight = {};
      list.forEach((o, i) => set(o, i, 0));
      const tick = t => { if (this.flight !== job || !this.root.isConnected) return; const u = t - t0; list.forEach((o, i) => set(o, i, ease((u - spread * i / n) / one))); u < one + spread ? requestAnimationFrame(tick) : extra(); }; requestAnimationFrame(tick);
    }
    extra() {   // lines, points and texts that belong to a result
      this.v.extra.innerHTML = this.data.solves.map((_, k) => this.seen(k) ? (this.shown[k].draw ?? []).map(d => d.t ? `<text class="${d.c}" transform="translate(${d.x} ${d.y}) scale(1 -1)" font-size="${d.z}">${esc(d.t)}</text>` : d.o ? `<circle class="${d.c}" cx="${d.o[0]}" cy="${d.o[1]}" r="${d.o[2]}"/>` : `<path class="${d.c}" d="${d.r.map(r => ring(r) + (d.z ? 'z' : '')).join('')}"/>`).join('') : '').join('');
    }
    bounds() {
      const { data } = this, b = [1e12, 1e12, -1e12, -1e12], add = (s, x, y, a = 0) => { const w = s.w / 2, h = s.h / 2, c = Math.abs(Math.cos(a)), t = Math.abs(Math.sin(a)), X = w * c + h * t, Y = w * t + h * c; b[0] = Math.min(b[0], x - X); b[1] = Math.min(b[1], y - Y); b[2] = Math.max(b[2], x + X); b[3] = Math.max(b[3], y + Y); };
      const pick = [...this.run].filter(k => this.seen(k));
      for (const k of pick) { const l = this.shown[k]; if (!l) continue; if (l.box) { b[0] = Math.min(b[0], l.box[0]); b[1] = Math.min(b[1], l.box[1]); b[2] = Math.max(b[2], l.box[2]); b[3] = Math.max(b[3], l.box[3]); } l.sh.forEach(([i, x, y]) => add(data.shapes[i], x, y)); const all = this.noneFits(l.p); for (let i = 0; i < l.p.length; i += 5) if (all || l.p[i + 4] >= 0) add(data.shapes[l.p[i]], l.p[i + 1], l.p[i + 2], l.p[i + 3] / 1e5); }
      if (!pick.length) data.solves.forEach((_, k) => { if (this.sheetOn?.[k]) this.shown[k].sh.forEach(([i, x, y]) => add(data.shapes[i], x, y)); });
      if (!pick.length || data.keep) { const here = this.about(), list = data.inputs.filter(d => this.placed.has(d.n) && (!here || here.has(d.n))); for (const d of list) for (const i of d.s) add(data.shapes[i], ...data.shapes[i].c); }
      return b[0] > b[2] ? null : b;
    }
    fitView(now) {
      const b = this.bounds(), W = this.view.clientWidth, H = this.view.clientHeight; if (!b || !W) return; const pad = 16, top = 30, k = Math.min((W - 2 * pad) / (b[2] - b[0] || 1), (H - pad - top) / (b[3] - b[1] || 1)), to = { k, x: W / 2 - k * (b[0] + b[2]) / 2, y: top + (H - top - pad) / 2 + k * (b[1] + b[3]) / 2 };
      const a = this.eye, show = c => { this.eye = c; this.v.cam.setAttribute('transform', `translate(${c.x} ${c.y}) scale(${c.k} ${-c.k})`); this.dotPut(); };
      if (a && Math.abs(a.k / to.k - 1) < 1e-4 && Math.abs(a.x - to.x) + Math.abs(a.y - to.y) < .5) return; if (now || !a || CALM.matches) return show(to);
      const job = this.eyeJob = {}, ka = Math.log(a.k), kb = Math.log(to.k), ca = [(W / 2 - a.x) / a.k, (H / 2 - a.y) / a.k], cb = [(W / 2 - to.x) / to.k, (H / 2 - to.y) / to.k];
      this.tween(900, t => { if (this.eyeJob !== job) return; if (t === 1) return show(to); const z = Math.exp(lerp(ka, kb, t)); show({ k: z, x: W / 2 - z * lerp(ca[0], cb[0], t), y: H / 2 - z * lerp(ca[1], cb[1], t) }); });
    }
    // ---- laser: the cutting path of a result, run by the player or dragged by the reader ----
    laserUI() {
      const k = this.now(), l = this.shown[k]?.laser; this.laser.hidden = !l;
      if (!l) { this.beamOn(false); return; }
      if (!this.laser.firstChild) {
        this.mode = 'once'; this.laser.innerHTML = `<div class="ghp-seg" role="radiogroup" aria-label="Picture"><button type="button" role="radio" data-l="parts">Parts</button><button type="button" role="radio" data-l="sep">Laser: separate outlines</button><button type="button" role="radio" data-l="once">Laser: cut once</button></div><div class="ghp-scrub"><button type="button" class="ghp-b" data-l="go"></button><input type="range" min="0" max="1000" value="0" step="any" aria-label="Position of the laser"></div><div class="ghp-num"></div>`;
        this.laser.addEventListener('click', e => { const m = e.target.closest('[data-l]')?.dataset.l; if (!m) return; if (m === 'go') return this.beaming ? this.beamStop() : this.beamGo(); this.stop(); if (m === 'parts') return this.beamOn(false); this.mode = m; this.at = 0; this.beamOn(true); this.beamGo(); });
        this.laser.addEventListener('keydown', e => { const d = { ArrowRight: 1, ArrowLeft: -1 }[e.key], b = e.target.closest('[role=radio]'); if (!d || !b) return; e.preventDefault(); const s = [...b.parentNode.children], n = s[(s.indexOf(b) + d + s.length) % s.length]; n.focus(); n.click(); });
        this.laser.querySelector('input').addEventListener('input', e => { this.beamStop(); this.beamAt(+e.target.value / 1000 * this.path.len); });
      }
      if (this.laserOf !== l) { this.laserOf = l; this.at = 0; if (this.beam) this.beamOn(true); }
      this.beamButtons();
    }
    beamButtons() { this.laser.querySelectorAll('[role=radio]').forEach(b => b.setAttribute('aria-checked', b.dataset.l === (this.beam ? this.mode : 'parts'))); this.laser.classList.toggle('on', !!this.beam); this.laser.querySelector('[data-l=go]').innerHTML = this.beaming ? '<svg viewBox="0 0 24 24"><path class="f" d="M7 5h4v14H7zM14 5h4v14h-4z"/></svg><span>Pause</span>' : '<svg viewBox="0 0 24 24"><path class="f" d="M8 5l11 7-11 7z"/></svg><span>Start</span>'; }
    beamOn(on) {
      this.beamStop(); this.beam = on; this.view.classList.toggle('dark', on); this.dot.hidden = !on; if (this.laser.firstChild) this.beamButtons(); if (!on) { this.v.beam.innerHTML = ''; return; }
      this.eyeJob = null; this.fitView(true);
      const lines = this.laserOf[this.mode].map(r => { const p = [[r[0], r[1]]]; for (let i = 2; i < r.length; i += 2) p.push([p.at(-1)[0] + r[i], p.at(-1)[1] + r[i + 1]]); const l = [0]; for (let i = 1; i < p.length; i++) l.push(l[i - 1] + Math.hypot(p[i][0] - p[i - 1][0], p[i][1] - p[i - 1][1])); return { p, l, d: ring(r) }; });
      const facts = m => { let cut = 0, air = 0, at = this.laserOf.home[0]; for (const r of this.laserOf[m]) { let x = r[0], y = r[1]; air += Math.hypot(x - at[0], y - at[1]); for (let i = 2; i < r.length; i += 2) { cut += Math.hypot(r[i], r[i + 1]); x += r[i]; y += r[i + 1]; } at = [x, y]; } return [cut * this.data.q, this.laserOf[m].length, air * this.data.q]; };
      // Moves with the laser off belong to the path, three times as fast as a cut.
      let len = 0, at = this.laserOf.home[0], air = ''; for (const a of lines) { a.at = at; a.gap = Math.hypot(a.p[0][0] - at[0], a.p[0][1] - at[1]) / 3; if (a.gap) air += `M${at.join(' ')}L${a.p[0].join(' ')}`; a.from = len += a.gap; len += a.l.at(-1); at = a.p.at(-1); } this.path = { lines, len };
      this.laser.querySelector('.ghp-num').innerHTML = '<table><thead><tr><th></th><th>Cut</th><th>Starts</th><th>Empty moves</th></tr></thead><tbody>' + [['sep', 'Separate outlines'], ['once', 'Cut once']].map(([m, t]) => { const f = facts(m); return `<tr class="${m === this.mode ? 'here' : ''}"><th scope="row">${t}</th><td>${num(f[0])} mm</td><td>${f[1]}</td><td>${num(f[2])} mm</td></tr>`; }).join('') + '</tbody></table>';
      const full = this.laserOf.sep.reduce((s, r) => { for (let i = 2; i < r.length; i += 2) s += Math.hypot(r[i], r[i + 1]); return s; }, 0); this.speed = full / 18;   // same speed in both cases
      this.v.beam.innerHTML = `<path class="air" d="${air}"/><path class="todo" d="${lines.map(a => a.d).join('')}"/><path class="cut" d=""/>`; this.beamAt(this.at || 0);
    }
    beamAt(s) {
      const { lines, len } = this.path; s = this.at = clamp(s, 0, len); let d = '', off = false, dot = this.laserOf.home[0];
      for (const a of lines) { const m = a.l.at(-1); if (s >= a.from + m - 1e-6) { d += a.d; dot = a.p.at(-1); continue; } const u = s - a.from; if (u < 0) { const t = clamp(1 + u / a.gap, 0, 1); dot = [lerp(a.at[0], a.p[0][0], t), lerp(a.at[1], a.p[0][1], t)]; off = true; break; } let i = 1; while (a.l[i] < u) i++; const t = (u - a.l[i - 1]) / (a.l[i] - a.l[i - 1] || 1); dot = [lerp(a.p[i - 1][0], a.p[i][0], t), lerp(a.p[i - 1][1], a.p[i][1], t)]; d += 'M' + a.p.slice(0, i).concat([dot]).map(q => q[0].toFixed(1) + ' ' + q[1].toFixed(1)).join('L'); break; }
      this.v.beam.children[2].setAttribute('d', d); this.dot.classList.toggle('off', off); this.dotAt = dot; this.dotPut(); this.laser.querySelector('input').value = s / len * 1000;
    }
    dotPut() { if (this.beam && this.dotAt && this.eye) this.dot.style.transform = `translate(${this.eye.x + this.eye.k * this.dotAt[0]}px,${this.eye.y - this.eye.k * this.dotAt[1]}px)`; }
    beamGo() {
      if (!this.beam) this.beamOn(true); if (this.at >= this.path.len - 1) this.at = 0; const me = this.beaming = {}; let last = 0; this.beamButtons();
      const tick = t => { if (this.beaming !== me || !this.root.isConnected) return; const dt = last ? Math.min(.05, (t - last) / 1000) : 0; last = t;
        this.beamAt(this.at + this.speed * dt);
        if (this.at >= this.path.len - 1e-6) return this.beamStop(); requestAnimationFrame(tick); }; requestAnimationFrame(tick);
    }
    beamStop() { if (this.beaming) { this.beaming = null; this.beamButtons(); } }
    viewInput() {
      let id = null; const pull = e => { const r = this.view.getBoundingClientRect(), x = (e.clientX - r.left - this.eye.x) / this.eye.k, y = (this.eye.y - e.clientY + r.top) / this.eye.k; let best = 1e18, at = 0; const far = this.path.len * .004;
        for (const a of this.path.lines) for (let i = 1; i < a.p.length; i++) { const [x1, y1] = a.p[i - 1], [x2, y2] = a.p[i], L = a.l[i] - a.l[i - 1] || 1, t = clamp(((x - x1) * (x2 - x1) + (y - y1) * (y2 - y1)) / L / L, 0, 1), s = a.from + a.l[i - 1] + t * L, d = Math.hypot(x1 + t * (x2 - x1) - x, y1 + t * (y2 - y1) - y) + Math.min(far, Math.abs(s - this.at) * .02); if (d < best) { best = d; at = s; } } this.beamAt(at); };
      this.view.addEventListener('pointerdown', e => { if (!this.beam || (e.pointerType !== 'mouse' && e.target !== this.dot)) return; e.preventDefault(); this.stop(); this.beamStop(); id = e.pointerId; this.view.setPointerCapture(id); pull(e); });
      this.view.addEventListener('pointermove', e => { if (e.pointerId === id && this.beam) pull(e); }); for (const n of ['pointerup', 'pointercancel']) this.view.addEventListener(n, e => { if (e.pointerId === id) id = null; });
      this.dot.addEventListener('keydown', e => { const d = { ArrowRight: 1, ArrowUp: 1, ArrowLeft: -1, ArrowDown: -1 }[e.key]; if (d) { e.preventDefault(); this.beamStop(); this.beamAt(this.at + d * this.path.len / 100); } });
    }

    leave() { this.stop(); this.token = this.resultJob = {}; this.liveJob?.stop(); this.beamStop(); this.size.disconnect(); this.gone = true; this.root.classList.remove('big'); document.documentElement.classList.remove('ghp-lock'); }
    wide() {
      this.big = !this.big; this.root.classList.toggle('big', this.big); document.documentElement.classList.toggle('ghp-lock', this.big); const b = this.head.querySelector('.ghp-wide'); b.setAttribute('aria-label', this.big ? 'Close the large view' : 'Large view'); b.title = b.getAttribute('aria-label'); b.focus();
      this.lastW = 0; requestAnimationFrame(() => { this.aim(true); this.fitView(true); });
    }
  }

  // The definition in Grasshopper 2 replaces what differs: components, wires, photos, files. Loaded only when it is chosen.
  const dress = async root => {
    const { one, base } = root; let data = one;
    if (version === 2 && one.gh2) { root.other ??= await fetch(base + one.gh2).then(r => r.ok ? r.json() : null).catch(() => null); if (root.other) data = { ...one, ...root.other }; }
    const old = root.player, was = old && { set: old.set, part: old.partNo(), big: old.big }; if (old) { if (old.data === data) return old; old.leave(); }
    const p = root.player = new Player(root, data, base); if (was) { for (const c of p.controls) if (c.v.includes(was.set[c.id])) p.set[c.id] = was.set[c.id]; p.full(was.part, true); if (was.big) p.wide(); } return p;
  };
  const choose = (v, from) => {
    version = v; try { localStorage.setItem('opennest-grasshopper', v); } catch { /* only for this page then */ }
    document.querySelectorAll('.gh-player[data-player][data-on="yes"]').forEach(root => root.one?.gh2 && dress(root).then(() => root === from && root.querySelector(`.ghp-ver [data-v="${v}"]`)?.focus({ preventScroll: true })));
  };
  const mount = async (root, base) => { const r = await fetch(`${base}${root.dataset.player}`); if (!r.ok) throw new Error(r.status); root.one = await r.json(); root.base = base; return dress(root); };
  window.OpenNestPlayer = { mount, getLayout, Player, el, num, clamp, lerp, ease, ring, PINK, CALM };
})();

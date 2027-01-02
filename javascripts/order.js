// "Nest in a given order": the parts stand in a row, go to the sheets one after another, and can be put into another order.
// First stored results of the solver (docs/assets/players/fixed_order_page.json, tools/docs/gen_players.py), after a change the same solver in the browser.
(() => {
  'use strict';
  const { el, num, clamp, lerp, ease, ring, CALM } = window.OpenNestPlayer, wait = ms => new Promise(r => setTimeout(r, ms));
  const PLAY = '<svg viewBox="0 0 24 24"><path class="f" d="M8 5l11 7-11 7z"/></svg><span>Play</span>', PAUSE = '<svg viewBox="0 0 24 24"><path class="f" d="M7 5h4v14H7zM14 5h4v14h-4z"/></svg><span>Pause</span>';
  const TICK = '<svg viewBox="0 0 24 24"><path d="M5 12.5l4.5 4.5L19 7.5"/></svg>';

  class Order {
    constructor(root, data) {
      Object.assign(this, { root, data, n: data.parts.length, mode: 'on', preset: 0, k: 0, live: null });
      this.order = data.orders[0].order.slice(); this.result = { on: data.orders[0].on, off: data.off }; this.source = 'stored';
      data.parts.forEach(p => p.d = p.r.map(r => ring(r) + 'z').join('')); this.build(); this.show(this.n);   // the finished layout first; Play shows how it comes about
    }
    part(i, cls = '') { const p = this.data.parts[i]; return `<g class="part ${cls}"><path d="${p.d}"/><text transform="translate(${p.t[0]} ${p.t[1] - p.t[2] * .36}) scale(1 -1)" font-size="${p.t[2]}">${i + 1}</text></g>`; }
    build() {
      const { root, data } = this, [w, h] = data.sheet; root.textContent = ''; root.dataset.on = 'yes'; root.style.minHeight = ''; root.setAttribute('role', 'group'); root.setAttribute('aria-label', 'Interactive example: nesting in a given order');
      const seg = (name, list, on) => `<div class="ghp-seg" role="radiogroup" aria-label="${name}">${list.map(([v, t], i) => `<button type="button" role="radio" data-${on}="${v}" aria-checked="${!i}">${t}</button>`).join('')}</div>`;
      root.innerHTML = `<div class="gho-top"><span class="gho-l">Input Order</span>${seg('Input Order', [['on', 'Loose'], ['off', 'Off']], 'mode')}<span class="gho-hint"></span></div>
        <div class="ghp-bar"><button type="button" class="ghp-b" data-a="back" aria-label="Back"><svg viewBox="0 0 24 24"><path d="M15 5l-7 7 7 7"/></svg><span>Back</span></button><button type="button" class="ghp-b ghp-main" data-a="next">Next part</button><button type="button" class="ghp-b" data-a="play"></button><input type="range" min="0" max="${this.n}" step="1" value="0" aria-label="Parts placed"><button type="button" class="ghp-b ghp-quiet" data-a="again"><svg viewBox="0 0 24 24"><path d="M5 12a7 7 0 1 0 2-5L5 9M5 4v5h5"/></svg><span>Start again</span></button></div>
        <div class="gho-stage"><p class="gho-l">Parts in input order</p><ol class="gho-row"></ol><p class="ghp-say" aria-live="polite"></p><div class="gho-sheets"></div><p class="gho-l gho-key"><span></span> fills a gap on an earlier sheet</p><svg class="gho-air" aria-hidden="true"></svg></div>
        <table class="gho-price"><thead><tr><th></th><th data-col="on">Loose</th><th data-col="off">Off</th></tr></thead><tbody></tbody></table>
        <div class="ghp-try"><p class="ghp-tryt">Change the order</p>${seg('Stored orders', data.orders.map((o, i) => [i, o.name]), 'preset')}<p class="gho-help">Or drag a part in the row. Keyboard: Shift and an arrow key.</p></div>
        <p class="ghp-foot"><b class="gho-from" role="status"></b> ${data.foot}</p>`;
      const q = s => root.querySelector(s); this.row = q('.gho-row'); this.say = q('.ghp-say'); this.sheets = q('.gho-sheets'); this.air = q('.gho-air'); this.bar = q('.ghp-bar'); this.range = q('input'); this.stage = q('.gho-stage'); this.hint = q('.gho-hint');
      this.row.innerHTML = this.order.map(i => { const p = data.parts[i], s = Math.max(p.w, p.h) * 1.06; return `<li><button type="button" class="gho-tile" data-i="${i}"><svg viewBox="${-s / 2} ${-s / 2} ${s} ${s}"><g transform="scale(1 -1)"><path d="${p.d}"/></g></svg><b>${i + 1}</b><i>${TICK}</i></button></li>`; }).join('');
      this.tiles = {}; this.row.querySelectorAll('.gho-tile').forEach(t => this.tiles[t.dataset.i] = t);
      root.addEventListener('click', e => { const b = e.target.closest('button'); if (!b) return; const { mode, preset, a } = b.dataset;
        if (mode) { this.stop(); this.mode = mode; this.show(this.k || this.n, true); } else if (preset) { this.stop(); this.usePreset(+preset); }
        else if (a === 'play') this.playing ? this.stop() : this.play(); else if (a) { this.stop(); if (a === 'next') this.step(); if (a === 'back') this.show(Math.max(0, this.k - 1)); if (a === 'again') this.show(0); } });
      this.range.addEventListener('input', () => { this.stop(); this.show(+this.range.value); });
      root.querySelectorAll('.ghp-seg').forEach(s => s.addEventListener('keydown', e => { const d = { ArrowRight: 1, ArrowLeft: -1 }[e.key]; if (!d) return; e.preventDefault(); const l = [...s.children], x = l[(l.indexOf(e.target) + d + l.length) % l.length]; x.focus(); x.click(); }));
      this.dragging();
    }

    // ---- what the layout says ----
    get at() { return this.result[this.mode]; }                                     // part -> [sheet, x, y, angle]
    count(r) { return 1 + Math.max(-1, ...r.map(p => p[0])); }
    // A part that lies on an earlier sheet than a part before it: it fills a gap.
    fills(r) { const out = new Set(); let top = 0; for (const i of this.order) { if (r[i][0] >= 0 && r[i][0] < top) out.add(i); top = Math.max(top, r[i][0]); } return out; }
    used(r) { const last = this.count(r) - 1; return Math.max(0, ...r.map((p, i) => { if (p[0] !== last) return 0; const c = Math.cos(p[3] / 1e5), s = Math.sin(p[3] / 1e5); return p[1] + Math.max(...this.data.parts[i].r.flatMap(q => { let x = q[0], y = q[1], m = c * x - s * y; for (let j = 2; j < q.length; j += 2) { x += q[j]; y += q[j + 1]; m = Math.max(m, c * x - s * y); } return m; })); })); }
    // How many sheets do not hold neighbours of the row only.
    mix(r) { const n = this.count(r); let m = 0; for (let s = 0; s < n; s++) { const at = this.order.flatMap((i, j) => r[i][0] === s ? [j] : []); if (at.length && at.at(-1) - at[0] >= at.length) m++; }
      return !m ? 'Every sheet holds neighbours of the row.' : (m === n ? 'Every sheet' : m === 1 ? 'One sheet' : `${m} of ${n} sheets`) + (m === 1 || m === n ? ' mixes numbers.' : ' mix numbers.'); }
    sentence(k) {
      if (!k) return this.mode === 'on' ? 'Press Play: number after number.' : 'Press Play: the solver chooses its own order.';
      const r = this.at, i = this.order[k - 1], s = r[i][0], before = this.order.slice(0, k - 1).map(j => r[j][0]), top = Math.max(0, ...before), name = `<b>Part ${i + 1}</b>`;
      if (s < 0) return `${name} fits nowhere and is left out.`;
      if (this.mode === 'off') return `${name} → sheet ${s + 1}.${k === this.n ? ' ' + this.mix(r) : ''}`;
      if (s < top) return `${name} fills a gap on sheet ${s + 1}.`;
      if (s > top && k > 1) return `${name} does not fit any more: it starts sheet ${s + 1}.`;
      return `${name} → sheet ${s + 1}.${k === this.n ? ' ' + this.mix(r) : ''}`;
    }

    // ---- drawing: k parts are placed ----
    show(k, move) {
      const { data } = this, [w, h] = data.sheet, r = this.at, n = Math.max(this.count(this.result.on), this.count(this.result.off)), fill = this.mode === 'on' ? this.fills(r) : new Set(), was = this.poses ?? {}; this.flight = null; this.air.innerHTML = '';
      this.k = k; const done = this.order.slice(0, k), now = done.at(-1);
      this.sheets.innerHTML = Array.from({ length: n }, (_, s) => { const on = done.filter(i => r[i][0] === s), list = on.slice(); return `<div class="gho-sheet${s >= this.count(r) ? ' free' : ''}"><p><b>Sheet ${s + 1}</b></p><svg viewBox="-6 -6 ${w + 12} ${h + 12}" data-s="${s}" role="img" aria-label="Sheet ${s + 1}: parts ${on.map(i => i + 1).join(', ') || 'none'}"><g transform="translate(0 ${h}) scale(1 -1)"><rect class="sheet" width="${w}" height="${h}"/>${on.map(i => `<g data-p="${i}" transform="translate(${r[i][1]} ${r[i][2]}) rotate(${r[i][3] / 1e5 * 180 / Math.PI})">${this.part(i, fill.has(i) ? 'fill' : '')}</g>`).join('')}</g></svg><p class="gho-list">${list.map(i => `<span class="${fill.has(i) ? 'fill' : ''}${i === now ? ' now' : ''}"${fill.has(i) ? ' title="Fills a gap on an earlier sheet"' : ''}>${i + 1}</span>`).join('') || '<em>empty</em>'}</p></div>`; }).join('');
      this.sheets.querySelectorAll('[data-p] text').forEach(t => { const a = r[t.closest('[data-p]').dataset.p][3] / 1e5 * 180 / Math.PI, p = data.parts[t.closest('[data-p]').dataset.p].t; t.setAttribute('transform', `translate(${p[0]} ${p[1]}) rotate(${-a}) scale(1 -1) translate(0 ${p[2] * .36})`); });
      this.order.forEach((i, j) => { const t = this.tiles[i]; t.className = 'gho-tile' + (j < k && k < this.n ? ' done' : '') + (j === k - 1 ? ' now' : ''); t.setAttribute('aria-label', `Part ${i + 1}, place ${j + 1}${j < k ? `, on sheet ${r[i][0] + 1}` : ''}`); });
      this.say.innerHTML = this.busy ?? this.sentence(k); this.range.value = k; this.range.setAttribute('aria-valuetext', `${k} of ${this.n} parts placed`);
      const b = this.bar.querySelector('[data-a=next]'); b.disabled = k === this.n; b.hidden = k === this.n; this.bar.querySelector('[data-a=play]').classList.toggle('ghp-main', k === this.n); this.bar.querySelector('[data-a=back]').disabled = !k; this.bar.querySelector('[data-a=play]').innerHTML = this.playing ? PAUSE : PLAY;
      this.root.querySelectorAll('[data-mode]').forEach(m => m.setAttribute('aria-checked', m.dataset.mode === this.mode)); this.root.querySelectorAll('[data-preset]').forEach(m => m.setAttribute('aria-checked', +m.dataset.preset === this.preset));
      this.root.querySelector('.gho-key').hidden = !fill.size; this.hint.textContent = this.mode === 'on' ? 'Your order, gaps may be filled' : 'The solver chooses the order'; this.root.querySelector('.gho-from').textContent = this.source === 'stored' ? 'On screen: stored result of the solver.' : `On screen: solved in your browser in ${this.source} s.`;
      this.price(fill); this.root.querySelectorAll('[data-col]').forEach(c => c.classList.toggle('here', c.dataset.col === this.mode));
      const poses = {}; if (move && !CALM.matches) this.glide(was); done.forEach(i => poses[i] = r[i]); this.poses = poses;
    }
    price() {
      const cell = m => { const r = this.result[m], c = this.count(r), first = this.order.filter(i => r[i][0] === 0), f = m === 'on' ? this.fills(r) : new Set(), left = r.filter(p => p[0] < 0).length; return [c, `${num(this.used(r) / this.data.scale)} of ${num(this.data.sheet[0] / this.data.scale)} mm`, first.map(i => `<span class="${f.has(i) ? 'fill' : ''}">${i + 1}</span>`).join(' '), left]; }, a = cell('on'), b = cell('off');
      const rows = [['Sheets needed', 0], ['Used on the last sheet', 1], ['Numbers on sheet 1', 2]]; if (a[3] || b[3]) rows.push(['Left out', 3]);
      this.root.querySelector('.gho-price tbody').innerHTML = rows.map(([t, i]) => `<tr><th scope="row">${t}</th><td data-col="on"${i === 2 ? ' class="gho-list"' : ''}>${a[i]}</td><td data-col="off"${i === 2 ? ' class="gho-list"' : ''}>${b[i]}</td></tr>`).join('');
    }
    glide(was) { const g = [...this.sheets.querySelectorAll('[data-p]')]; g.forEach(e => e.animate?.([{ opacity: was[e.dataset.p] ? .15 : 0 }, { opacity: 1 }], { duration: 420, easing: 'ease-out' })); }

    // ---- one part flies from the row to its sheet ----
    async step(ms = 420) {
      if (this.k >= this.n) return; const i = this.order[this.k], [s, x, y, a] = this.at[i], me = {}; this.show(this.k); this.tiles[i].classList.add('now'); this.flight = me;
      if (s < 0 || CALM.matches) return this.show(this.k + 1);
      this.say.innerHTML = this.sentence(this.k + 1); const o = this.stage.getBoundingClientRect(), t = this.tiles[i].querySelector('svg').getBoundingClientRect(), v = this.sheets.querySelector(`[data-s="${s}"]`).getBoundingClientRect(), p = this.data.parts[i], k0 = t.width / (Math.max(p.w, p.h) * 1.06), k1 = v.width / (this.data.sheet[0] + 12);
      const from = [t.left - o.left + t.width / 2, t.top - o.top + t.height / 2], to = [v.left - o.left + (x + 6) * k1, v.top - o.top + (this.data.sheet[1] + 6 - y) * k1]; this.air.innerHTML = this.part(i, 'fly'); const g = this.air.firstChild, t0 = performance.now(), deg = a / 1e5 * 180 / Math.PI;
      await new Promise(done => { const tick = now => { if (this.flight !== me || !this.root.isConnected) return done(); const u = clamp((now - t0) / ms, 0, 1), e = ease(u), k = lerp(k0, k1, e); g.setAttribute('transform', `translate(${lerp(from[0], to[0], e)} ${lerp(from[1], to[1], e)}) scale(${k} ${-k}) rotate(${deg * e})`); u < 1 ? requestAnimationFrame(tick) : done(); }; requestAnimationFrame(tick); });
      if (this.flight === me) this.show(this.k + 1);
    }
    async play() {
      if (this.k >= this.n) this.show(0); const me = this.playing = {}; this.show(this.k);
      while (this.playing === me && this.k < this.n && this.root.isConnected) { const k = this.k; await this.step(190); if (this.playing !== me) return; if (this.k === k) break; const i = this.order[k], news = this.mode === 'on' && (this.fills(this.at).has(i) || (k && this.at[i][0] > Math.max(...this.order.slice(0, k).map(j => this.at[j][0])))); for (let t = 0; t < (news ? 480 : 0) && this.playing === me; t += 60) await wait(60); }
      if (this.playing === me) this.stop();
    }
    stop() { if (!this.playing) return; this.playing = null; this.show(this.k); }

    // ---- another order ----
    sort() { this.order.forEach(i => this.row.append(this.tiles[i].parentNode)); }
    usePreset(j) { this.live?.stop(); this.live = null; this.busy = null; const o = this.data.orders[j]; this.preset = j; this.order = o.order.slice(); this.result.on = o.on; this.source = 'stored'; this.mode = 'on'; this.sort(); this.show(this.n, true); }
    place(i, to) { const from = this.order.indexOf(i); if (from === to) return false; this.order.splice(from, 1); this.order.splice(to, 0, i); this.sort(); return true; }
    async solve(i) {
      this.live?.stop(); const live = window.OpenNestLive; if (!live?.supported()) { this.usePreset(0); this.say.textContent = 'This browser cannot run the solver. Choose one of the stored orders.'; return; }
      const { data } = this, u = data.scale, pts = r => { let x = r[0], y = r[1]; const p = [[x / u, y / u]]; for (let j = 2; j < r.length; j += 2) p.push([(x += r[j]) / u, (y += r[j + 1]) / u]); return p; }, order = this.order.slice(), t0 = performance.now();
      this.preset = -1; this.mode = 'on'; const j = order.indexOf(i), put = list => { const r = data.parts.map(() => [-1, 0, 0, 0]); for (const p of list) r[order[p.part]] = [p.sheet, Math.round(p.x * u), Math.round(p.y * u), Math.round(p.angle * Math.PI / 180 * 1e5)]; this.result.on = r; this.source = ((performance.now() - t0) / 1000).toFixed(1); };
      this.busy = `Part ${i + 1} now comes ${j ? 'after part ' + (order[j - 1] + 1) : 'first'}. The solver runs in your browser …`; this.root.classList.add('busy'); this.show(this.n);
      const run = this.live = live.nest({ solver: 'OpenNest2', parts: order.map(k => ({ outline: pts(data.parts[k].r[0]), holes: data.parts[k].r.slice(1).map(pts), copies: 1, rotations: data.options.rotations })), sheets: [{ width: data.sheet[0] / u, height: data.sheet[1] / u, copies: data.copies }], options: { ...data.options, inputOrder: true }, seconds: 6,
        onProgress: info => { if (this.live === run && info.kind === 'best' && info.placements?.length) { put(info.placements); this.show(this.n); } } });
      try { const res = await run; if (this.live !== run) return; put(res.placements); this.busy = null; this.live = null; this.root.classList.remove('busy'); this.show(this.n, true); const s = this.result.on[i][0]; this.say.innerHTML = `<b>Part ${i + 1}</b> now comes ${j ? 'after part ' + (order[j - 1] + 1) : 'first'} and lies on ${s < 0 ? 'no sheet' : 'sheet ' + (s + 1)}. ${this.count(this.result.on)} sheets are needed.`; }
      catch (e) { if (this.live !== run) return; this.live = null; this.busy = null; this.root.classList.remove('busy'); this.usePreset(0); this.say.textContent = 'The solver could not run in this browser. Choose one of the stored orders.'; }
    }
    dragging() {
      let d = null; const row = this.row;
      row.addEventListener('pointerdown', e => { const t = e.target.closest('.gho-tile'); if (!t || e.button) return; d = { t, i: +t.dataset.i, x: e.clientX, y: e.clientY, id: e.pointerId, on: false, from: this.order.indexOf(+t.dataset.i) }; });
      row.addEventListener('pointermove', e => {
        if (!d || e.pointerId !== d.id) return; const dx = e.clientX - d.x, dy = e.clientY - d.y; if (!d.on) { if (Math.hypot(dx, dy) < 6) return; d.on = true; this.stop(); row.setPointerCapture(d.id); d.t.classList.add('held'); row.classList.add('moving'); this.say.innerHTML = `Drop <b>part ${d.i + 1}</b> at its new place in the order.`; this.home = d.t.parentNode.getBoundingClientRect(); }
        const cells = [...row.children], at = cells.findIndex(c => { const r = c.getBoundingClientRect(); return e.clientX >= r.left && e.clientX < r.right && e.clientY >= r.top && e.clientY < r.bottom; });
        if (at >= 0 && this.order[at] !== d.i) this.place(d.i, at);
        d.t.style.transform = ''; const r = d.t.parentNode.getBoundingClientRect(); d.t.style.transform = `translate(${e.clientX - r.left - r.width / 2}px,${e.clientY - r.top - r.height / 2}px) scale(1.12)`;
      });
      const end = e => { if (!d || e.pointerId !== d.id) return; const j = d; d = null; j.t.style.transform = ''; j.t.classList.remove('held'); row.classList.remove('moving'); if (j.on) { this.moved = performance.now(); if (e.type === 'pointercancel') { this.place(j.i, j.from); this.show(this.k); return; } if (this.order.indexOf(j.i) !== j.from) this.solve(j.i); else this.show(this.k); } };
      row.addEventListener('pointerup', end); row.addEventListener('pointercancel', end);
      row.addEventListener('click', e => { const t = e.target.closest('.gho-tile'); if (!t || performance.now() - (this.moved ?? -1e9) < 80) return; this.stop(); this.show(this.order.indexOf(+t.dataset.i) + 1); t.focus(); });
      row.addEventListener('keydown', e => { const t = e.target.closest('.gho-tile'), s = { ArrowRight: 1, ArrowLeft: -1 }[e.key]; if (!t || !s) return; e.preventDefault(); const i = +t.dataset.i, to = clamp(this.order.indexOf(i) + s, 0, this.n - 1); if (e.shiftKey) { if (this.place(i, to)) { t.focus(); clearTimeout(this.later); this.later = setTimeout(() => this.solve(i), 600); } } else this.tiles[this.order[to]].focus(); });
    }
  }
  window.OpenNestOrder = { mount: async (root, base) => { const r = await fetch(`${base}${root.dataset.order}`); if (!r.ok) throw new Error(r.status); return root.player = new Order(root, await r.json()); } };
})();

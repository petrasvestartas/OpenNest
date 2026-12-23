// Computes the stored results behind the figures of the solver pages: node tools/web/figures.mjs [name ...]
// Everything comes from the engines in docs/javascripts/wasm. Parts are made up. Output: docs/javascripts/data/*.json
import { readFileSync, writeFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import path from 'node:path';
import { run } from './run.mjs';

const out = path.join(path.dirname(fileURLToPath(import.meta.url)), '../../docs/javascripts/data');
const r1 = v => Math.round(v * 10) / 10, r2 = v => Math.round(v * 100) / 100;
const round = (ring, f = r1) => ring.map(p => [f(p[0]), f(p[1])]);
const save = (name, data) => { const s = JSON.stringify(data); writeFileSync(path.join(out, name + '.json'), s); console.log(name, s.length, 'bytes'); };
const place = (ring, x, y, a) => { const c = Math.cos(a * Math.PI / 180), s = Math.sin(a * Math.PI / 180); return ring.map(p => [c * p[0] - s * p[1] + x, s * p[0] + c * p[1] + y]); };
const box = ring => { const x = ring.map(p => p[0]), y = ring.map(p => p[1]); return [Math.min(...x), Math.min(...y), Math.max(...x), Math.max(...y)]; };
const circle = (r, n = 28, x = r, y = r) => Array.from({ length: n }, (_, i) => [r1(x + r * Math.cos(2 * Math.PI * i / n)), r1(y + r * Math.sin(2 * Math.PI * i / n))]);
const area = ring => Math.abs(ring.reduce((s, p, i) => { const q = ring[(i + 1) % ring.length]; return s + p[0] * q[1] - q[0] * p[1]; }, 0)) / 2;

export const kit = {
  bracket: { outline: [[0, 0], [88, 0], [88, 26], [26, 26], [26, 72], [0, 72]] },
  clamp:   { outline: [[0, 0], [78, 0], [78, 54], [60, 54], [60, 18], [18, 18], [18, 54], [0, 54]] },
  frame:   { outline: [[0, 0], [92, 0], [92, 64], [0, 64]], holes: [[[13, 13], [13, 51], [79, 51], [79, 13]]] },
  gusset:  { outline: [[0, 0], [70, 0], [12, 58], [0, 58]] },
  chevron: { outline: [[0, 0], [40, 18], [80, 0], [80, 22], [40, 42], [0, 22]] },
  bar:     { outline: [[0, 0], [118, 0], [118, 16], [0, 16]] },
  disc:    { outline: circle(17) },
  wedge:   { outline: [[0, 0], [52, 8], [58, 40], [10, 46]] },
};
const part = (name, copies) => ({ ...kit[name], copies, name });
const W = 300, H = 200;

const figures = {
  kit() { save('kit', kit); },

  // What the figures "live" show before anybody presses Run: the same parts and settings as at their start (LIVE and SETS[0] in solver_figures.js).
  async live() {
    const mixed = { bracket: 5, clamp: 4, frame: 2, gusset: 5, chevron: 3, bar: 3, disc: 6, wedge: 4 }, parts = Object.keys(kit).filter(n => mixed[n]).map(n => part(n, mixed[n])), all = {};
    const set = { OpenNest2: [{ generations: 10, rotations: 4 }, 90], OpenNest1: [{ generations: 6, rotations: 4, spacing: 5 }, 90], OpenNestCollision: [{ iterations: 2000 }, 90], OpenNestConstructive: [{ rotations: 8 }, 5] };
    for (const [solver, [options, seconds]] of Object.entries(set)) {
      const r = await run({ solver, parts, sheets: [{ width: W, height: H, copies: 12 }], seconds, options: { spacing: 4, seed: 1, inputOrder: false, ...options } });
      all[solver] = { placed: r.placed, requested: r.requested, sheets: r.sheets, milliseconds: Math.round(r.milliseconds), placements: r.placements.map(p => [p.part, p.sheet, r2(p.x), r2(p.y), r2(p.angle), p.mirrored ? 1 : 0]) };
      console.log(' ', solver, r.placed, 'of', r.requested, 'on', r.sheets);
    }
    save('live', all);
  },

  // Where one part may go beside others, for every 15 degrees.
  async nofit() {
    const scenes = [
      { name: 'One part', placed: [['bracket', 105, 62, 0]], moving: 'gusset' },
      { name: 'Four parts', placed: [['bracket', 14, 14, 0], ['clamp', 216, 18, 90], ['disc', 146, 116, 0], ['frame', 196, 124, 0]], moving: 'gusset' },
    ];
    for (const s of scenes) {
      const rings = s.placed.map(([n, x, y, a]) => place(kit[n].outline, x, y, a));
      s.angles = [];
      for (let a = 0; a < 360; a += 15) {
        const r = await run({ task: 'regions', placed: rings, part: place(kit[s.moving].outline, 0, 0, a), width: W, height: H });
        s.angles.push({ noFit: r.noFit.map(l => l.map(q => round(q))), allowed: r.allowed.map(q => round(q)), inner: box(r.inner[0]).map(r1) });
      }
    }
    save('nofit', { width: W, height: H, step: 15, scenes });
  },

  // OpenNest2 with a single layout: which place each part gets under the four packing rules.
  async steps() {
    const parts = [part('frame', 1), part('bracket', 2), part('clamp', 1), part('gusset', 2), part('chevron', 1), part('bar', 1), part('disc', 2)];
    const rules = [];
    for (const placement of ['gravity', 'box', 'squeeze', 'bottom left']) {
      const steps = [];
      const res = await run({ solver: 'OpenNest2', parts, sheets: [{ width: W, height: H }], trace: true,
        options: { placement, population: 1, generations: 1, rotations: 4, elementHoles: false } }, i => steps.push(i));
      const placed = [], list = [];
      for (const p of steps[0].placements.filter(p => p.sheet === 0)) {
        const ring = kit[parts[p.part].name].outline, turned = place(ring, 0, 0, p.angle);
        const step = { part: parts[p.part].name, x: r2(p.x), y: r2(p.y), angle: r1(p.angle) };
        const ref = [turned[0][0] + p.x, turned[0][1] + p.y];
        const reg = await run({ task: 'regions', placed, part: turned, width: W, height: H });
        step.allowed = reg.allowed.map(q => round(q));
        const all = placed.flat(), score = q => {
          const now = all.concat(turned.map(v => [v[0] - turned[0][0] + q[0], v[1] - turned[0][1] + q[1]])), b = box(now), m = box(now.slice(all.length));
          const pull = 0.1 * Math.hypot((m[0] + m[2]) / 2, (m[1] + m[3]) / 2);
          if (placement === 'gravity') return 2 * (b[2] - b[0]) + b[3] - b[1] + pull;
          if (placement === 'box') return (b[2] - b[0]) * (b[3] - b[1]) / 100 + pull;
          if (placement === 'squeeze') return area(hull(now)) / 100;
          return m[0] + m[1] / 1000;
        };
        if (placed.length) {
          // The corners of the allowed area and two points on every edge: the positions the solver compares.
          const tries = new Map();
          for (const loop of reg.allowed) loop.forEach((q, i) => {
            const n = loop[(i + 1) % loop.length];
            for (const t of [0, 1 / 3, 2 / 3]) { const v = [r1(q[0] + t * (n[0] - q[0])), r1(q[1] + t * (n[1] - q[1]))]; tries.set(v.join(), v); }
          });
          step.tries = [...tries.values()].map(q => [...q, r1(score(q))]);
          step.score = r1(score(ref));
          const best = Math.min(...step.tries.map(t => t[2]));
          if (step.score > best * 1.011 + 0.2 && placement !== 'bottom left') console.log('  ', placement, 'step', list.length, step.score, 'best of this angle', best);
        }
        list.push(step); placed.push(place(ring, p.x, p.y, p.angle));
      }
      const b = box(placed.flat());
      rules.push({ name: placement, steps: list, width: r1(b[2]), height: r1(b[3]) });
      console.log('  ', placement, list.length, 'parts', r1(b[2]), 'x', r1(b[3]));
    }
    save('steps', { width: W, height: H, rules });
  },

  // Every layout the genetic search of OpenNest2 tries.
  async generations() {
    const parts = [part('frame', 1), part('bracket', 3), part('clamp', 2), part('gusset', 3), part('chevron', 2), part('bar', 1), part('wedge', 2), part('disc', 2)];
    let pick = null;
    for (let seed = 1; seed <= 12; seed++) {
      const all = [];
      await run({ solver: 'OpenNest2', parts, sheets: [{ width: 280, height: 200, copies: 3 }], trace: true, options: { seed, generations: 14 } }, i => all.push(i));
      const best = []; let f = Infinity;
      all.forEach(c => { if (c.fitness < f) { f = c.fitness; best.push(c.generation); } });
      const later = new Set(best.filter(g => g > 0)).size;
      if (!pick || later > pick.later) pick = { seed, all, later };
    }
    const sheets = c => new Set(c.placements.filter(p => p.sheet >= 0).map(p => p.sheet)).size;
    console.log('  seed', pick.seed, 'better in', pick.later, 'later generations; sheets', sheets(pick.all[0]), '->', Math.min(...pick.all.map(sheets)));
    save('generations', { width: 280, height: 200, seed: pick.seed, parts: parts.map(p => p.name),
      runs: pick.all.map(c => ({ g: c.generation, f: r2(c.fitness), p: c.placements.map(p => [p.part, p.sheet, r1(p.x), r1(p.y), Math.round(p.angle * 10) / 10]) })) });
  },

  // OpenNestCollision packing one sheet, round by round.
  async squeeze() {
    const parts = [part('bracket', 3), part('clamp', 2), part('gusset', 3), part('chevron', 2), part('wedge', 2), part('bar', 1), part('disc', 3)];
    const all = [];
    const res = await run({ solver: 'OpenNestCollision', parts, sheets: [{ width: 224, height: 200, copies: 2 }], trace: true, options: { iterations: 1500, seed: 6 } }, i => all.push(i));
    console.log('  rounds', all.length, 'width', all[0].width, '->', all.at(-1).width, 'placed', res.placed, 'sheets', res.sheets);
    const first = all.filter(i => i.placements && i.placements[0]?.sheet === 0 && i.placements.length === res.requested);
    // Close steps at the start, where most happens; every round keeps its two numbers.
    const keep = first.filter((_, i) => i < 40 || i % Math.max(1, Math.round((first.length - 40) / 110)) === 0 || i === first.length - 1);
    save('squeeze', { width: 224, height: 200, parts: parts.map(p => [p.name, p.copies]), rounds: first.length,
      frames: keep.map(i => ({ n: i.round, o: r2(i.overlap), w: r1(i.width), p: i.placements.map(p => [p.part, r1(p.x), r1(p.y), Math.round(p.angle * 10) / 10]) })),
      final: res.placements.map(p => [p.part, r1(p.x), r1(p.y), r1(p.angle), p.sheet]) });
  },

  // The circles that OpenNestCollision puts into two parts.
  async circles() {
    const data = {};
    for (const name of ['bracket', 'clamp', 'chevron', 'disc']) data[name] = (await run({ task: 'circles', part: kit[name].outline })).map(c => c.map(r1));
    save('circles', data);
  },

  // OpenNestConstructive's rule, one part after another, from each of the four corners.
  async greedy() {
    const names = ['frame', 'bracket', 'bracket', 'clamp', 'gusset', 'gusset', 'chevron', 'wedge', 'bar', 'disc', 'disc'];
    names.sort((a, b) => area(kit[b].outline) - area(kit[a].outline));
    const corners = [];
    for (const corner of [0, 1, 2, 3]) {
      const placed = [], steps = [];
      for (let i = 0; i < names.length; i++) {
        const rows = await run({ task: 'positions', parts: names.map(n => kit[n].outline), angles: 8, placed, next: i, corner, limit: 1, width: W, height: H });
        const up = r => corner & 2 ? H - r[4] : r[6], down = r => corner & 2 ? H - r[6] : r[4], left = r => corner & 1 ? W - r[5] : r[3];
        const ranked = rows.map(r => ({ angle: Math.round((r[0] + 360) % 360), x: r2(r[1]), y: r2(r[2]), far: r1(up(r)), side: r1(left(r)), near: r1(down(r)) }))
          .sort((a, b) => a.far - b.far || a.side - b.side || a.near - b.near);
        steps.push({ part: names[i], tries: ranked });
        if (ranked.length) placed.push([i, ranked[0].angle, ranked[0].x, ranked[0].y]);
      }
      console.log('  corner', corner, 'placed', placed.length, 'of', names.length, 'height', Math.max(...steps.filter(s => s.tries.length).map(s => s.tries[0].far)));
      corners.push(steps);
    }
    save('greedy', { width: W, height: H, corners });
  },

  // Each better layout OpenNestConstructive finds in 20 seconds.
  async improve() {
    const parts = [part('frame', 3), part('bracket', 6), part('clamp', 5), part('gusset', 6), part('chevron', 5), part('wedge', 5), part('bar', 4), part('disc', 6)];
    let pick = null;
    for (const seed of [1, 2, 3]) {
      const all = [];
      const r = await run({ solver: 'OpenNestConstructive', parts, sheets: [{ width: W, height: H, copies: 6 }], seconds: 20, options: { seed } }, i => all.push(i));
      const sheets = c => new Set(c.placements.map(p => p.sheet)).size;
      console.log('  seed', seed, all.length, 'layouts', all.map(c => sheets(c) + '/' + c.placements.length).join(' '));
      if (!pick || all.length > pick.all.length) pick = { seed, all };
    }
    save('improve', { width: W, height: H, seconds: 20, requested: parts.reduce((n, p) => n + p.copies, 0), parts: parts.map(p => p.name),
      layouts: pick.all.map(c => ({ t: Math.round(c.milliseconds / 10) / 100, p: c.placements.map(p => [p.part, p.sheet, r1(p.x), r1(p.y), r1(p.angle)]) })) });
  },

  // One setting at a time, several seeds each: how many sheets the same parts need.
  async settings(only) {
    const all = JSON.parse(readFileSync(new URL('jobs.json', import.meta.url), 'utf8')), names = ['Mixed', 'Curved', 'Notched', 'Triangles'];
    const sweeps = [
      ['OpenNest2', 'Iterations', 'generations', [1, 5, 10, 20, 40]], ['OpenNest2', 'Rotations', 'rotations', [1, 2, 4, 8, 16]], ['OpenNest2', 'Gap', 'spacing', [0, 2, 4, 8, 12]],
      ['OpenNestCollision', 'Iterations', 'iterations', [250, 500, 1000, 2000, 4000]],
      ['OpenNestConstructive', 'Seconds', 'seconds', [1, 2, 5, 10, 20]], ['OpenNestConstructive', 'Rotations', 'rotations', [1, 2, 4, 8, 16]],
    ].filter(s => !only || s[0] === only);
    const list = [];
    for (const [solver, label, key, values] of sweeps) {
      const rows = [];
      for (const value of values) for (let seed = 1; seed <= 4; seed++) {
        const row = { v: value, s: seed, u: 0, ms: 0 };
        for (const name of names) {
          const parts = all[name], options = { spacing: 4, seed, iterations: 4000 }, job = { solver, parts, sheets: [{ width: W, height: H, copies: 8 }], options, seconds: solver === 'OpenNestConstructive' ? 5 : 0 };
          if (key === 'seconds') job.seconds = value; else options[key] = value;
          // Processor time, not time on the clock: other programs were running.
          const start = process.cpuUsage(), r = await run(job), cpu = process.cpuUsage(start), by = {};
          if (r.placed < r.requested) console.log('   parts missing:', solver, name, value, seed);
          for (const p of r.placements) if (p.sheet >= 0) (by[p.sheet] ??= []).push(...place(parts[p.part].outline, p.x, p.y, p.angle));
          // The last sheet counts by the strip its parts take up: the smaller of used width and used height.
          const share = Object.values(by).map(q => { const b = box(q); return Math.min(b[2] / W, b[3] / H, (W - b[0]) / W, (H - b[1]) / H); });
          const used = share.length - 1 + Math.min(...share);
          row.u += used / names.length; row.ms += (cpu.user + cpu.system) / 1000 / names.length;
          if (name === 'Notched') { row.n = r2(used); row.p = r.placements.map(p => [p.part, p.sheet, r1(p.x), r1(p.y), r1(p.angle)]); }
        }
        row.u = r2(row.u); row.ms = Math.round(row.ms); rows.push(row);
      }
      const mean = (v, k) => rows.filter(r => r.v === v).reduce((a, r) => a + r[k], 0) / 4;
      console.log('  ', solver, label, values.map(v => v + ': ' + r2(mean(v, 'u')) + ' (' + Math.round(mean(v, 'ms')) + ' ms)').join('  '));
      // One layout per value is kept: that of the seed in the middle.
      for (const v of values) rows.filter(r => r.v === v).sort((a, b) => a.u - b.u).forEach((r, i) => { if (i !== 1) { delete r.p; delete r.n; } });
      list.push({ solver, label, values, rows });
    }
    save('settings' + (only ?? ''), { width: W, height: H, parts: all.Notched, sweeps: list });
  },
};
function hull(pts) {
  const s = [...pts].sort((a, b) => a[0] - b[0] || a[1] - b[1]), half = list => {
    const h = [];
    for (const p of list) { while (h.length > 1 && (h.at(-1)[0] - h.at(-2)[0]) * (p[1] - h.at(-2)[1]) - (h.at(-1)[1] - h.at(-2)[1]) * (p[0] - h.at(-2)[0]) <= 0) h.pop(); h.push(p); }
    return h.slice(0, -1);
  };
  return half(s).concat(half(s.reverse()));
}

const wanted = process.argv.slice(2);
for (const [name, make] of Object.entries(figures)) if (!wanted.length || wanted.includes(name)) await make();
// settings takes long; settings:SOLVER runs one solver and writes data/settingsSOLVER.json, to be joined with the others.
for (const w of wanted) if (w.startsWith('settings:')) await figures.settings(w.slice(9));

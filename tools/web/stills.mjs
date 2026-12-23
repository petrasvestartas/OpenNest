// Writes the figures of the solver pages with a still picture, which stays when JavaScript is off:
// node tools/web/stills.mjs -> docs/_figures/solver_*.html. Run it after figures.mjs.
import { readFileSync, writeFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import path from 'node:path';

const root = path.join(path.dirname(fileURLToPath(import.meta.url)), '../../docs');
const data = name => JSON.parse(readFileSync(path.join(root, 'javascripts/data', name + '.json'), 'utf8'));
const kit = data('kit'), r1 = v => Math.round(v * 10) / 10;
const turn = (ring, x, y, a) => { const c = Math.cos(a * Math.PI / 180), s = Math.sin(a * Math.PI / 180); return ring.map(p => [c * p[0] - s * p[1] + x, s * p[0] + c * p[1] + y]); };
const loops = rings => rings.map(r => 'M' + r.map(p => r1(p[0]) + ' ' + r1(p[1])).join('L') + 'Z').join('');
const put = (name, x, y, a, c = 'sf-part') => `<path class="${c}" d="${loops([kit[name].outline, ...(kit[name].holes ?? [])].map(r => turn(r, x, y, a)))}"/>`;
const rect = (x, y, w, h, c = 'sf-sheet') => `<rect class="${c}" x="${x}" y="${y}" width="${w}" height="${h}"/>`;
const svg = (w, h, inner, label) => `<svg viewBox="0 0 ${w} ${h}" role="img" aria-label="${label}"><g transform="matrix(1 0 0 -1 0 ${h})">${inner}</g></svg>`;

const RUNS = 'Runs the real solver', STORED = 'Real result, stored', IDEA = 'Drawing of the idea';
const pictures = {
  nofit() {
    const d = data('nofit'), s = d.scenes[0], a = s.angles[0], o = [70, 150];
    return svg(d.width, d.height, rect(0, 0, d.width, d.height) + `<path class="sf-free" d="${loops(a.allowed)}"/>` + s.placed.map(p => put(...p)).join('') +
      a.noFit.map(l => `<path class="sf-nofit" d="${loops(l)}"/>`).join('') + put(s.moving, o[0], o[1], 0) + `<circle class="sf-dot" cx="${o[0]}" cy="${o[1]}" r="4.5"/>`, 'A fixed part, its no-fit outline and a part beside it');
  },
  steps() { const d = data('steps'); return svg(d.width, d.height, rect(0, 0, d.width, d.height) + d.rules[0].steps.map(s => put(s.part, s.x, s.y, s.angle)).join(''), 'Ten parts placed by OpenNest2'); },
  generations() {
    const d = data('generations'), best = d.runs.reduce((a, b) => b.f < a.f ? b : a), gap = 14;
    const one = (r, x) => rect(x, 0, d.width, d.height) + r.p.filter(p => p[1] === 0).map(p => put(d.parts[p[0]], p[2] + x, p[3], p[4])).join('');
    return svg(2 * d.width + gap, d.height, one(d.runs[0], 0) + one(best, d.width + gap), 'First sheet of the first layout and of the best one');
  },
  circles() {
    const c = data('circles').bracket;
    return svg(260, 130, rect(0, 0, 260, 130) + put('bracket', 60, 28, 0) + put('clamp', 110, 48, 0) + c.map(q => `<circle cx="${q[0] + 60}" cy="${q[1] + 28}" r="${q[2]}" fill="none" stroke="#fff" stroke-width=".7"/>`).join(''), 'Two overlapping parts and circles inside one of them');
  },
  squeeze() { const d = data('squeeze'); return svg(d.width, d.height, rect(0, 0, d.width, d.height) + d.final.map(p => put(d.parts[p[0]][0], p[1], p[2], p[3])).join(''), 'Sixteen parts on one sheet'); },
  greedy() { const d = data('greedy'); return svg(d.width, d.height, rect(0, 0, d.width, d.height) + d.corners[0].map(s => put(s.part, s.tries[0].x, s.tries[0].y, s.tries[0].angle)).join(''), 'Eleven parts placed from the lower left corner'); },
  improve() {
    const d = data('improve'), l = d.layouts.at(-1), gap = 14, n = 1 + Math.max(...l.p.map(p => p[1]));
    return svg(n * (d.width + gap) - gap, d.height, Array.from({ length: n }, (_, k) => rect(k * (d.width + gap), 0, d.width, d.height)).join('') + l.p.map(p => put(d.parts[p[0]], p[2] + p[1] * (d.width + gap), p[3], p[4])).join(''), 'The best layout');
  },
  settings() {
    const d = data('settings'), l = d.sweeps[0].rows.filter(r => r.p).at(-1), gap = 14, n = 1 + Math.max(...l.p.map(p => p[1]));
    return svg(n * (d.width + gap) - gap, d.height, Array.from({ length: n }, (_, k) => rect(k * (d.width + gap), 0, d.width, d.height)).join('') + l.p.map(p => `<path class="sf-part" d="${loops([turn(d.parts[p[0]].outline, p[2] + p[1] * (d.width + gap), p[3], p[4])])}"/>`).join(''), 'One of the layouts');
  },
  voxels() {
    let s = rect(0, 0, 300, 160);
    for (let i = 0; i < 30; i++) for (let j = 0; j < 16; j++) if ((j < 2 && i < 7) || (j < 5 && i < 2) || (j < 2 && i > 8 && i < 19)) s += `<rect x="${10 * i + .4}" y="${10 * j + .4}" width="9.2" height="9.2" fill="#010101"/>`;
    return svg(300, 160, s, 'Parts made of square cells');
  },
  spacing: () => svg(260, 110, rect(0, 0, 260, 110) + put('bracket', 8, 8, 0) + put('clamp', 90, 8, 0), 'Two parts with a gap'),
  compare() {
    const d = data('compare'), j = d.jobs[0], gap = 14; let x = 0, inner = '';
    for (const r of j.runs.filter(r => !r.solver.includes(','))) {
      const n = 1 + Math.max(...r.p.map(p => p[1]));
      for (let k = 0; k < n; k++) inner += rect(x, k * (d.height + gap), d.width, d.height);
      for (const p of r.p) inner += `<path class="sf-part" d="${loops([j.parts[p[0]].outline, ...j.parts[p[0]].holes].map(q => turn(q, p[2] + x, p[3] + p[1] * (d.height + gap), p[4])))}"/>`;
      x += d.width + 40;
    }
    return svg(x - 40, 2 * d.height + gap, inner, 'The same parts nested by three solvers');
  },
  pack3d: () => svg(300, 20, '', 'Empty'),
  live: () => svg(300, 200, rect(0, 0, 300, 200), 'An empty sheet'),
};
const NOJS = '<noscript><p class="sf-say">Switch JavaScript on to use this figure.</p></noscript>';
const figures = {
  nofit: ['Where may a part go?', STORED, 'Drag the black part with the dot around the fixed one.',
    'The pink line is the <b>no-fit outline</b>: the path of the dot when the part slides once around the fixed part. The pink area is where the dot may be. Keyboard: arrow keys, R turns.'],
  steps: ['One part after another', STORED, 'Each part goes to the allowed place with the lowest score.',
    'Small dots are the places that are compared, the outlined part is the one just placed. Nothing is moved afterwards, so the order decides a lot.'],
  generations: ['Trying many orders', STORED, 'The solver places all parts again and again, each time in another order.',
    'Each dot in the chart is a complete layout. Pink dots were the best so far. White numbers give the order in which the parts were placed.'],
  circles: ['How much do two parts overlap?', IDEA, 'Drag the right part onto the left one.',
    'The circles are those the solver puts into the parts. The bar grows with the depth of every crossing and the size of the smaller circle. The solver adds a factor for the size of the parts. “Push apart” is a simple imitation.'],
  squeeze: ['Pressing the strip together', STORED, 'The pink line is the end of the strip. It moves left as soon as no parts overlap.',
    'Pink marks overlap. The upper curve is the length of the strip, the lower one the overlap that the solver measures. One processor core, seed 6.'],
  greedy: ['The best place for the next part', STORED, 'The grey outlines are the best place at each of eight angles.',
    'The pink line shows how far the part reaches from the starting edge. The angle that reaches least far is taken. Click a bar to compare another angle.'],
  improve: ['From a first layout to a better one', STORED, 'Every better layout the solver found in 20 seconds.',
    'Pink parts are new or have moved. After a quarter of the time the solver only improves the best layout. The steps come from one run with one processor core.'],
  voxels: ['Every position at once', IDEA, 'The box and the parts are made of small cells.',
    'A flat drawing with 30 x 16 cells. The solver does the same with cubes, in three directions, for 48 cubes along the longest side of the box.'],
  pack3d: ['Try it', RUNS, 'Press Run to pack 26 parts into a box.', 'The same C++ code as in the component, compiled for the browser. It uses one processor core. The slider follows the order of placing: largest first.'],
  spacing: ['Where the gap comes from', IDEA, 'Every outline grows by half the spacing.', 'Pale pink: what is added around each part and taken away from the sheet. The solver lets the grown outlines touch.'],
  compare: ['Same parts, three solvers', STORED, 'Six jobs, solved by all three solvers.',
    'Pink number: least material. Mean of five seeds; the drawing is the middle one. The last sheet counts by the part of it that is used. The conditions are below the table.'],
  settings: ['What one setting changes', STORED, 'Click a column. Each dot is one seed, lower is better.',
    'Each dot is the mean of four made-up jobs. The last sheet counts by the part of it that is used, so 2.4 means two full sheets and 40 % of a third. Everything else keeps its default value, the gap is 4, OpenNestConstructive gets 5 seconds. Browser version of the solvers, one processor core, processor time.'],
};
const live = {
  live_opennest2: ['OpenNest2', 'Try OpenNest2'], live_opennest1: ['OpenNest1', 'Try OpenNest1'], live_collision: ['OpenNestCollision', 'Try OpenNestCollision'],
  live_constructive: ['OpenNestConstructive', 'Try OpenNestConstructive'], live_race: ['OpenNest2 OpenNestCollision OpenNestConstructive', 'The same parts, three solvers'],
};
for (const [file, [solvers, title]] of Object.entries(live)) figures[file] = [title, RUNS, 'Press Run to nest the parts.',
  'The same C++ code as in the component, compiled for the browser. It uses one processor core' + (file === 'live_race' ? ' per solver' : '') + ', so Rhino is faster. Nothing leaves your computer.', solvers];

for (const [name, [title, kind, say, caption, solvers]] of Object.entries(figures)) {
  const sf = solvers ? 'live' : name;
  let picture;
  try { picture = pictures[sf](); } catch (e) { console.log('left out:', name, e.message); continue; }
  writeFileSync(path.join(root, '_figures', `solver_${name}.html`), `<figure class="sf" data-sf="${sf}"${solvers ? ` data-solvers="${solvers}"` : ''}>
<div class="sf-head"><div class="sf-title"><b>${title}</b><span>${kind}</span></div><p class="sf-say">${say}</p>${NOJS}</div>
<div class="sf-stage"><div class="sf-still">${picture}</div></div>
<figcaption>${caption}</figcaption>
</figure>
`);
}

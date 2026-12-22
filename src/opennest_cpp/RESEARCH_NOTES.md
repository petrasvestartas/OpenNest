# nfp_research — experiment log

Protocol: one lever per experiment/commit, A/B-ed on `nfp_bench` (datasets rects/concave/rings,
seeds 7..47) vs the rolling baseline CSV. Keep if median util_strip +>=0.3pp on the target
dataset, nothing regresses >0.2pp, overlap_area ~ 0, speed levers within 15% on quality-neutral
runs. Refuted levers are reverted and logged here.

## Phase 0 — harness + correctness

### BUG-1 FIXED: multi-loop NFPs truncated to the largest loop (overlap!)
Clipper2's `MinkowskiSum` is a *boundary sweep* (union of edge quads). Its output is a set of
loops: the outer NFP boundary, possibly **multiple disjoint/pinched CCW lobes** (concave parts),
plus CW interior loops that are either **genuine pockets** (B fits inside A's concavity) or the
**deep-overlap artifact** (annulus interior). The old code (`process()`, `getOuterNfp`) kept only
the single largest loop:
- convex pairs: accidentally correct (artifact dropped),
- concave pairs: REAL exclusion lobes discarded → parts placed inside a dropped lobe, including
  EXACTLY on top of an identical part (repro: `out/part5.txt` seed 17, two copies coincident,
  overlap = exactly one part area = 28905.7).

Fix (NfpWorker.cpp): keep ALL loops. Primary = largest CCW loop; other CCW loops become children
with `forbiddenLobe=true` (emitted with outer winding so the NonZero union keeps them forbidden);
CW loops are kept as holes only if `isGenuineNfpHole()` validates that B placed inside does not
overlap A (artifact loops dropped — their area stays covered by the outer fill). Same treatment
in `Process2` (Boost path concatenated multiple outer paths into one self-intersecting ring).
`thenIterate` preserves lobes when swapping in hole-IFPs; `getInnerNfp` filters lobes out of IFP
loops. NOTE: this diverges from the C#/deepnest reference BY DESIGN — the reference has the same
bug class.

### BUG-2 FIXED: inner/outer NFP cache key collision (density loss + misplacements)
`getInnerNfp` cached sheet-IFP entries without setting `DbCacheKey.Type` (default 0). Sheet and
part `source` numbering both start at 0, so IFP key (sheet0, partJ, ARot=0, rotJ) was IDENTICAL
to the outer pair key (part0@0°, partJ@rotJ). Whichever inserted first poisoned the other:
getOuterNfp could return a sheet IFP as a "pair NFP" (giant exclusion → density loss) and
getInnerNfp could return a pair NFP as the "sheet region" (tiny/wrong feasible region →
misplacements). Fix: `Type=1` on all inner-fit insert/find. (Pre-fix this poisoning *masked*
BUG-1 on some datasets by making exclusions oversized.)

Verification: 3 datasets x modes {0,1} x 5 seeds — overlap_area = 0.000000 on all 30 runs.

Debug tooling kept (env-gated): `NFP_VERIFY_PLACE=1` traces every placement and flags positions
strictly inside the combined NFP; `NFP_DUMP_PAIR=1` dumps every pair NFP computed by `process()`.
Bench probes: `--probeNfp rotA rotB` (NFP loop dump + on-top containment check), `--dumpDataset`,
`--dumpPlacements`.

## Baseline (post-fix)
See `out/baseline.csv` (gens 20, pop 30, seeds 7-47). Gravity is the best placement
(rects .880, concave .636, rings .530); squeeze is 10-20x slower at equal-or-worse util.
Hole-fill unused — parts never nest inside part holes (Q2 target).

## Phase 1 — speed levers (all KEPT, all placement-bit-identical)

| Lever | What | Wall effect (concave m0 gens10 pop20 unless noted) |
|---|---|---|
| S2 | scalar bbox scoring, lazy PlacementItem, dead hull stores deleted | gravity neutral; squeeze -20% |
| S1 | incremental clipCache union read path (deepnest parity) + >=360 rotation-key normalization | rects -15%, concave -13%, rings -4% |
| S3 | squeeze hull: pre-sorted merge + monotone chain (same D3 chain/shoelace) | squeeze -51% (cum. -68% vs pre-S2) |
| S5 | sheetNfpClipperCache wired (IFP clipper conversion memoized); inpairs -> unordered_set | concave -17% cumulative vs pre-S1 |
| S4 | thread pool | DEFERRED — mode-1 gen-parallel (production default) forces inner UseParallel=false; no spawn on the hot path |

MEASURED (NFP_PROFILE, concave m0): placeParts = 80% of wall, only 68 NFP computes —
remaining cost is the per-candidate Clipper Difference/Union Execute, i.e. the algorithm
itself. Further whole-solve speed needs structural change (not micro-opt); Phase 2
converts the won speed into quality at fixed --timeBudget instead.

## Phase 2 — quality levers (fixed --timeBudget 10s, mode 1, gravity, 5 seeds)

### Q1 KEPT (recommendation): tryAllRotations=true
At fixed 10s budget (vs q1-control, same exe): rects .8836→.8871 (+0.35pp),
concave .6523→.6701 (+1.78pp), rings .5306→.5305 (neutral). Phase-1 speedups made
evaluating every rotation affordable; best-rotation beats first-valid-rotation.
ACTION for production: flip the OpenNest plugin's default (the C-API just passes the
flag through; faithful mode keeps it forced off). Bench experiments now run --tryAllRotations.

### Q3 REFUTED: diverse seeded initial GA population
width-desc/height-desc/irregularity-desc + 2 shuffles replacing 5 mutants-of-adam:
rects .8871→.8871 (=), concave .6701→.6677 (−0.24pp), rings = . No gain anywhere, small
concave regression — at a 10s budget the GA already explores the order axis; deterministic
seeds just displace early mutation diversity. Reverted.

### Q4b KEPT: origin-anchored gravity pull (non-faithful)
gravityWeight distance now measured to the SHEET ORIGIN instead of the layout centroid
(placeParts + compaction). vs q1-allrot: rects .8871→.8991 (+1.20pp), concave
.6701→.6733 (+0.32pp), rings = . Probe: 4 fillers now pack 2x2 corner-aligned inside a
200^2 hole (previously fragmented). Note rings util_strip is pinned at .5305 by the host
arrangement (fillers in holes don't change strip width) — it can't see this lever.

### Q5 KEPT: compactionPasses 2 -> 4 (default)
10 seeds at fixed budget: 4 >= 2 everywhere (concave +0.6pp, rects +0.2pp); 2 was the
WORST of {0,2,4} (comp0 also beats comp2 on concave — compaction at fixed wall budget
trades GA generations for polish; 4 is the safe pick, never worse than 2).

### Q6 REFUTED (both variants): fitness re-normalization
Q6a (pure width fraction): rects +0.72pp, rings +0.23pp, BUT concave −0.4pp in two
independent seed batches. Q6c (normalized (2wFrac+hFrac)/3): rects −0.70pp, concave net
negative. INSIGHT: the GA is RANK-based, so the old "mixed-unit" fitness already ranks
single-sheet layouts by its dominant term 2w+h (gravity minarea); the variants merely
RE-WEIGHTED the objective (pure-w helps rects / hurts concave; ~w+h the reverse). There
is no universal winner on this axis — the theoretical "unit cleanup" has no practical
content for rank selection. Reverted. (Multi-sheet pressure: the +sheetarea term already
dominates = sheet count first; also fine.)

### Config sweeps REFUTED (defaults already optimal at fixed budget, concave)
edgeSamples: 0 → −0.15pp, 4 → −0.21pp vs default 2. populationSize: 20 → −0.61pp,
50 → −0.84pp, 120 (the PRODUCTION default!) → −0.59pp vs 30. RECOMMENDATION: the GH
plugin should send populationSize ~30, not 120 — at a fixed time budget the large
population wastes budget on per-generation breadth instead of generations.

## HEADLINE (fixed 10s budget, engine defaults each side, 5 seeds, mode 1 gravity)
post-bugfix engine with old defaults  →  final engine (S1-S5 + Q1/Q4b/Q5 defaults):
- rects:   util_strip .8832 → .9010  (+1.78pp)
- concave: util_strip .6433 → .6792  (+3.59pp)
- rings:   .5305 → .5305 (strip width is host-arrangement-bound; the in-hole packing
  improvement is real — see holetest2 probe — but invisible to this metric)
Plus the two correctness fixes: BEFORE this branch, concave layouts could contain parts
placed exactly on top of each other (overlap ~107k mm^2 on the concave dataset) and the
inner/outer cache collision silently corrupted feasible regions. SVGs: out/final_svg/.

## Phase 3 — literature-driven levers (GitHub survey: libnest2d, jagua-rs/sparrow, TOPOS,
## Burke touching-perimeter; full survey in the session notes)

### P3-contact KEPT: touching-perimeter near-tie re-ranking (+ tol widened to 1%)
Among candidates within 1% of the best bbox/gravity score, pick the max contact length
(part boundary collinear-overlap vs placed parts + sheet; AABB prefilter; 64-eval cap).
Cumulative: rects .9010 -> .9099 (+0.89pp), concave +0.3pp pooled; wall unchanged.
Implements the #1-ROI technique from the literature survey (Burke et al.; reported
+4-8pp there — our gravity term already captured part of that headroom).

### P3 es4-under-contact REFUTED
edgeSamples 4 with contact scoring: rects neutral, concave batches split (-0.47/+0.26,
pooled -0.1pp). Vertex+2-sample candidates remain sufficient.

### P3 hull-growth term REFUTED (w=1)
score += w * hullArea(layout+part)/layoutDiag in bbox modes (squeeze-pressure at gravity
speed, reusing the S3 merged-sorted hull): rects exactly neutral (.9099), concave batches
split +0.44/-0.32 (pooled +0.06). Third lever in a row inside the concave noise band.
Reverted (was env-gated NFP_HULL_W).

### P3-slide KEPT (weak): continuous slide-to-contact in compaction
Ray-cast from the current position toward origin (left/down/diagonal) to the first
feasible-boundary hit; presample+ternary the score along the ray; accept on improvement
(landing-feasibility insurance). concave +0.39pp b1 / +0.03 b2 (pooled +0.21pp), rects
neutral, ZERO regressions in 20 cells, wall unchanged. Default on (config.slideCompaction).
Designed + adversarially code-verified by the breakthrough-design workflow (two judges,
6/6, both footguns they flagged were addressed: pointInPolygon-nullopt=feasible, presample
for non-convex box score).

### P3 strip-width shrink phase REFUTED (two configurations)
Post-GA phase narrowing the sheet's right edge level by level (sheet-template surgery +
source bump invalidating only IFP cache entries; GA population carried, fitness reset per
level; best-feasible snapshot kept). v1 (50/50 split, r=3%): rects -0.11, concave -0.39/+0.08.
v2 (75/25, r=1%, longer slices): WORSE - concave -0.92/-0.62, rects exactly flat (levels
never land). MECHANISM CONFIRMED on 1/10 seeds (+0.66pp when a level succeeds) but the
GA-greedy cannot re-establish 45-part feasibility at W*(1-r) within affordable slices:
every second stolen from generation throughput costs more than levels return. Consistent
with comp0>comp2: at 10s budgets this engine is GENERATION-THROUGHPUT-BOUND. The
sparrow-style shrink only works with temporary-overlap exploration + separation - a
different solve paradigm (= the nest_physics engine on the other research branch). The
natural breakthrough beyond this point is a HYBRID: NFP engine produces the layout,
physics-style compressor finishes it (cross-branch integration, out of scope here).

### MEASUREMENT WALL: concave 5-seed batch variance is ~±0.4pp
Levers below ~0.5pp on concave now need 10+ seeds or a harder dataset (ESICUP SHIRTS/
SWIM via the file: loader) to resolve.

### Remaining (un-implemented) levers from the survey, by expected ROI
1. **Warm-start 2-opt / beam search on insertion order** (+3-6pp lit.): needs placeParts
   to accept a prefix layout (cache partial layouts, re-place only the suffix after a
   swap). ~400-700 LOC restructuring. Biggest remaining NFP-compatible lever.
2. **Pocket/waste minimization scoring** (+2-4pp lit.): score -= w * trapped-void area
   (convex-hull-of-union minus union, incremental hull). ~250 LOC.
3. **Pairwise sliding compaction along NFP edges** (+1-3pp lit.): true slide (not just
   re-place at vertices, which our compaction already does).
4. **Two-phase exploration->compression with strip shrink + separation** (sparrow,
   +8-15pp lit.): the next PARADIGM, not an increment — overlap-penalty search with
   width shrinking. NOTE: this is architecturally the nest_physics engine on the other
   research branch; the NFP engine's natural endpoint may be feeding its layouts to a
   physics-style compressor as a finishing pass.
Calibration from ESICUP literature: BL+GA ~80-83%, NFP+TOPOS ~87-89%, sparrow ~88-90%.

### Q2 scope finding: hole-fill WORKS post-fix, but FRAGMENTS the hole
Probe (out/holetest.txt, holetest2.txt): a filler IS placed inside a host's hole (the
thenIterate hole-IFP children survive the union as feasible islands — the Type-collision
fix unblocked this). BUT in-hole positions are scored by the GLOBAL bbox (indifferent
among interior positions) + gravityWeight toward the LAYOUT centroid + tie-breaks on the
rotation-dependent SHIFT value, so fillers scatter mid-hole and fragment it: 4x80^2
fillers fit a 200^2 hole geometrically, only 2 land inside. The Q2 lever is therefore
IN-ISLAND packing bias (absolute bottom-left position tie-break / origin-anchored
gravity), not missing hole regions. addHoleFillRegions (part-in-part for parts placed
ON the sheet) remains a separate, smaller lever.

## Keep input order (NfpOptions.inputOrder, 2026-12-22)

Keep input order (default: false). True: parts are placed one after another in the order they are
supplied, copies of one part together; only rotation and position are optimised. A later part may still
fill a gap on an earlier sheet, so sheets do not strictly follow the order. A part that fits nowhere is
left out and the sequence goes on. Usually packs less tightly. False: the solver chooses the order.

Decision, confirmed 2026-12-22: the option exists because users sometimes ask for it. Only the placement
order is fixed. Gap filling on earlier sheets stays allowed: it saves material and never takes space from
an earlier part. No stricter per-sheet mode.

How it works
- Everything is in the C++ engine. No largest-first seed, no order swaps, no size sorting in the rectangle
  fast path, and a sheet that takes nothing does not end the run (a later one may be larger).
- With the order fixed and tryAllRotations on, all candidates would be the same. So each gene is either free
  (the placement picks the best angle) or locked to its own angle (PopulationItem::rotationLocked).
- Sheets are filled one at a time, each going through the remaining parts in input order. The layout is the
  same as placing part by part, each on the first sheet with room for it.
- Results repeat exactly for a seed: angles are rounded to the NFP cache keys (canonicalAngle). Without the
  option the last bit of a threaded run can vary with thread timing (seen on the base commit, ~6e-14).

Cost, used length summed over the sheets, option on against off (synthetic parts, 3 seeds, 20 generations,
Grasshopper defaults; tools/input_order_test.py --quality):

| case | parts as given | largest first | smallest first |
|---|---|---|---|
| mixed (36 parts) | +4.6% | -0.7% | +18.0% |
| oversized part (24 of 26 fit) | +0.5% | +3.2% | +5.2% |
| part and sheet holes (31) | +2.5% | -3.6% | +70.5%, 4 sheets instead of 3 |
| per-part angle limits (27) | +2.9% | -0.8% | +10.8% |
| rectangles (53) | +0.9% | +1.7% | +17.4% |
| rectangles, sheet void (53 of 54 fit) | -1.4% | +10.9% | +7.6% |

Small parts first is the expensive order. Largest first costs little.

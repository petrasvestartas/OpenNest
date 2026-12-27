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
an earlier part. A stricter per-sheet mode followed on 2026-12-23, see below.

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

### Strict order (inputOrder 2, 2026-12-23)

Asked for by a user: sheets are packed and cut one after another, so the sheet number must never fall along the order. A part
that does not fit on the current sheet closes it. It goes to the next sheet that can take it; sheets in between stay empty. A
part that fits on no remaining sheet, even an empty one, is left out and closes nothing.

- What the search can improve: angles and positions, as before, and one more step in `placeParts`: when the next part does not
  fit, the parts of the sheet and that part are placed again together, largest first (`placeTogether`). The set of parts on a
  sheet is fixed by the order, the way they are placed is not. The rectangle fast path does the same (`packTogether`).
- Pairs, tidy finish and moves between sheets stay off, as with 1. The further searches of `exactFit` run, each one strict.
- Cost on ten jobs (20 to 70 rectangles or concave parts, sheets 700 x 500, 3 seeds, settings of OpenNest2;
  `tests/strict_order_test.py --table`): 1 needs 5 % more sheets and 7 % more length than 0, 2 needs 14 % and 14 %.
- `nest_constructive` has the same two modes as flags 131072 and 262144 (`ordered_search.hpp`).

## Session 2026-12-22: validity, NFP speed, search (branch nfp-solver-improve)

Harness: `tools/nfp_job.py` (jobs from tools/validation/instances.py, ESICUP strips, bench3dm instances;
every layout goes through tools/validation/layout_validator.py; clearance applied by the driver),
`tests/nfp_tests.cpp` (ctest, `-DNFP_BUILD_TESTS=ON`), `tools/exact_mode_sweep.py`, `tools/simplify_bench.py`.
Budgets are generations x population (Grasshopper values: 10 x 10, exact NFP, all rotations, gravity), one
thread (`NFP_THREADS=1` caps every engine thread). Research switches without an ABI field are read from the
environment as `NFP_X_<NAME>` (see `toConfig` / `nfp_nest_ex`).

### BUG-3 FIXED: a part placed inside another part (exact mode, the Grasshopper default)
The pair NFP is Clipper's boundary sweep of one outline along the other. Where B fits wholly inside A the
sweep leaves a hole; the engine filtered such holes by a point test. When the hole TOUCHES the outer loop
(flush fits: equal edge lengths, grid-aligned parts) Clipper returns hole and outline as one loop and the
filter never sees it, so the inside counted as allowed. `minkowskiNfpLoops` unions the sweep with A - b0 and
a0 - B (the exact filled sum). Found on jakobs1 (2 of 5 seeds), fu (5 of 10), shirts (10 of 10).
Sweeps, exact mode, 3 generations: 13 classic instances x 10 seeds: 15 of 130 layouts overlapped, now 0;
150 generated grid-aligned jobs x 2 seeds: 111 of 300, now 0. Tags v2.91.0.0 to v2.96.0.0 have the old code.
Tests: nfp_deep_overlap_fused_with_outer, fu_exact_mode_layout_has_no_overlap (NFP_TEST_NOFILL=1 fails).

### BUG-4 FIXED: crash and lost hole pockets for parts with holes
Boost.Polygon's convolution with holes crashed (SIGSEGV in polygon_arbitrary_formation) for 16 of 960
ring / disc angle pairs of the synthetic `holes` job and returned NFPs without the hole pocket for others.
Outside faithful mode parts with holes now use the Clipper outline sum plus the inner-fit polygon of every
hole (`computeOuterNfp`), and the inner-fit polygon is C minus sweep(C, -B) (`clipperInnerFit`).
Test: ring_and_disc_nfp_does_not_crash (NFP_TEST_LEGACY=1 fails).

### Speed (all KEPT, layouts unchanged unless noted)
Profile first: on `concave` (34 parts, free rotation) 151.5 s of 163 s placement was pair-NFP computation.
- Symmetric cache: NFP(A@a, B@b) = R(a) NFP(A@0, B@(b-a)), NFP(B, A) = -NFP(A, B); angles on a 1/1024 degree
  lattice so differences are exact. One Minkowski sum per (unordered pair, relative angle).
- Convex pieces (`ConvexDecomp.h`): each outline is cut once (ear clipping + Hertel-Mehlhorn); the pair sum
  is the union of the pairwise convex sums (linear edge merges), unioned in levels (per piece of A, then a
  balanced tree). A single union of all pair sums is quadratic in the pairs: 238 s for 10 pair NFPs of two
  240-point blobs, 0.2 s levelled.
- The sweep kept every vertex-to-vertex position a_i - b_j on the NFP outline as a vertex, and the placement
  only tries vertices. `addVertexSumsOnBoundary` puts them back on the sums of ClipperFast.h; without them mao lost
  3.4 pp and shirts 2.0 pp (median, 5 seeds). With them the layouts equal the sweep's.
- Contact re-ranking skips placed parts whose box is clear of the candidate.
Results: concave 10 x 10: 658 s -> 11 s; holes 188 s -> 12 s; mixed_sheets 372 s -> 18 s; multi_sheet
403 s -> 20 s; blobs (240 points, exact, one generation of 10): 251.7 s -> 1.9 s.

### Search (NfpOptions::extendedSearch, 0 in the C ABI; the interfaces switch it on, see the last section)
Per-part placement-rule gene (height weight of the gravity score: 1, 0 or 0.5), fitness by used length
(fitnessHeightWeight 0; since 2026-12-26 fitnessRest, the same on strips, see the last section), no individual evaluated twice, insert moves at rate 0.3. Same number of evaluations.
10 seeds, median strip utilisation, classic -> extended: albano 82.39 -> 83.19, dagli 79.33 -> 81.87,
fu 83.20 -> 83.64, jakobs1 61.24 -> 81.65, mao 76.55 -> 78.76, marques 83.07 -> 86.01, shirts 81.81 -> 83.33,
swim 65.63 -> 65.97, trousers 86.47 -> 86.60. Synthetic jobs (3 seeds, sheets + used fraction of the last,
lower is better): concave 1.253 -> 1.200, mixed_sheets 1.791 -> 1.746, multi_sheet 2.857 -> 2.831,
identical 0.813 -> 0.792, rotations 1.337 -> 1.358 (the one loss), holes and thin equal.
Why it works: `2w + h` keeps the layout a compact blob and leaves sheet height unused (jakobs1 used 3000 of
4000); length-only fills the height but loses on other part mixes (dagli -4.7 pp when forced for all parts).
Letting each part choose removes the per-instance trade-off.

Measured and NOT kept (5 seeds, median change against the same build):
- heightWeight 0 for all parts: jakobs1 +16.3, mao +2.8, but dagli -4.7, albano -1.5, fu -1.6.
- heightWeight 0.5 for all: dagli -4.1, trousers -2.1.
- compactionPasses 4 (Grasshopper passes 0): mixed, -1.4 .. +2.3.
- 4 x generations: +0.0 .. +3.1; the GA stalls early (see "next").
- cleanFitness (fitness from the final bounding box only): jakobs1 -4.1, fu -1.4.
- duplicate avoidance alone: shirts +4.4, dagli -1.6; with insert moves: jakobs1 +4.7, dagli -2.2. Kept
  only inside extendedSearch.
- one placement rule per INDIVIDUAL (policyGene 1) with length fitness: jakobs1 +16.3 but dagli -2.4; the
  per-part gene (policyGene 2) is better on 7 of 9 and is what extendedSearch uses.
- jostle (layout-derived orders, `NestConfig::jostle`, prototype from branch sota-research): mode 2 gave
  -4.1 .. +0.9 alone and nothing on top of the policy gene. Off.
Under inputOrder the per-part gene gains on 7 of 9 strips (fu +2.3, jakobs1 +4.7, trousers +1.6,
albano -0.6).

### Outline simplification
- `NfpParams::simplify` (convex hull of every part) is ignored by the C API (`NFP_X_ALLOWHULL=1` restores it).
- Non-exact mode: Douglas-Peucker + outward offset used the absolute 4 x curveTolerance (2.88); it now also
  obeys 0.5 % of the outline's diagonal and 5 % of the smallest part's short side. 40 L shapes of 6 x 7 on
  30 x 20 sheets: 40 sheets before, 3 now (exact: 3). Test simplified_outlines_keep_the_shape.
- `OuterSimplify.h` + `NfpOptions::simplifiedSearch` (off): enclosing simplifier, search on it, one exact
  placement of the best order and rotations, better layout returned. Numbers: tools/simplify_bench.py.

### Placement type 3 = bottom-left (new; 0..2 unchanged)
Leftmost free position, then lowest; no bounding-box, gravity or contact term. Not wired in nest_job.cpp
(it still maps 3 to squeeze). Median strip utilisation, 5 seeds, gravity / bottom-left / squeeze / box:
albano 82.4 / 79.6 / 71.4 / 83.0, dagli 80.2 / 78.8 / 66.0 / 77.3, fu 82.6 / 79.9 / 61.0 / 75.9,
jakobs1 61.2 / 75.4 / 33.8 / 40.8, mao 78.7 / 76.9 / 68.3 / 34.9, marques 82.4 / 78.6 / 81.1 / 35.5,
shirts 81.8 / 81.4 / 82.2 / 81.5, swim 65.7 / 65.7 / 54.2 / 66.3, trousers 86.1 / 79.4 / 82.5 / 87.0.
Gravity stays the best single rule; bottom-left beats squeeze on 6 of 9 and is 2 to 3 times faster.

### REFUTED then fixed: flat union of the per-piece results
The first levelled union merged the per-piece unions as one flat NonZero path list. A per-piece union can
have a hole, and as a flat list that hole cancelled area covered by another piece, so the NFP missed
forbidden positions (overlaps on 5 open rings + 5 bars). Groups are now merged pairwise as subject and clip.
Guard: symmetric_and_convex_nfp_match_direct_sweep compares 507 pairs (stars, L, channel, open rings, bar,
blob, comb) with the independent boundary sweep; tools/exact_mode_sweep.py has a `curved` family (rings,
holes, sheet holes, blobs), which however did NOT catch this defect; tools/simplify_bench.py does.
Lesson: an NFP speed change needs the pairwise area comparison on ring-like shapes, not only layout sweeps.

### Old versus new at equal generations (strip_bench3.py, seeds 31 to 50, density points, s.e.)
3 generations: jakobs2 +0.07 (0.07), dagli -0.02 (0.13), jakobs1 -0.01 (0.43), shapes1 -0.15 (0.21), mao and
marques identical. 10 generations: jakobs2 -0.55 (0.56), dagli +0.15 (0.17), jakobs1 -0.30 (0.45),
shapes1 -0.37 (0.21), mao identical, marques +0.18 (0.13). CPU time 0.6 to 0.9 of the old one on these
small jobs. shapes1 is the only one beyond one standard error; not explained yet.

### Next
- The GA stalls after a few generations (mao: same result at 3 and 30 generations). The order mutation is
  local (adjacent swaps at 10 %); try a restart / perturbation schedule and warm-start 2-opt on the best
  order before touching the placement rule again.
- Hull-utilisation placement rule and F = sum(U^2) for bins (research/sota_2026/nfp.md items 3 and 4): not done.
- Hand the final layout to nest_physics for compression (item 7).

### BUG fixed: simplifiedSearch with copies (quantity above 1)
The exact pass passes every copy as its own part in replay order and gave copies their part's source id;
NestingContext groups parts by source id, so instances were regrouped: the replay order was lost and
transforms went to other copies (overlaps, parts off the sheet; rings + bars, 4 of 60 sweep runs). Copies
now stay separate parts and share NFPs through NestConfig::sourceAlias. Test
simplified_search_with_copies_is_valid. Sweep: `exact_mode_sweep.py lib N seeds rings simplified`.
The default path was not affected (the option is off).

### simplifiedSearch against exact, 10 x 10, one thread (10 seeds strips, 3 seeds synthetic)
Same layouts as exact on albano, dagli, fu, jakobs1, mao, marques, shirts, trousers (few-point outlines:
the option falls back or replays the same result) at 1.0 to 1.6 times the time. swim (the one strip with
many-point curves): median 63.55 against 65.63, same time. Synthetic: holes 5.4 s against 12.0 s, thin
0.9 against 1.9, rotations 2.5 against 4.1 (and 1.249 against 1.337 sheets-equivalent), identical 0.7
against 1.2; but mixed_sheets 26 s against 16 s and multi_sheet 32 s against 16 s (2.888 against 2.857).
Small many-point jobs (tools/simplify_bench.py): 2 to 7 times faster than exact, same sheets.
Verdict: not a default. Exact became fast enough that the second pass often costs more than the search
saves; keep the option for jobs with hundreds of points per outline.

### Why more generations bring little (NFP_PROFILE=2 prints the best fitness per generation)
mao, seed 1, classic: strip density 76.05 % at 10, 30 and 100 generations. The best fitness does change
(generations 2, 3, 8, 9) but only in the gravity term (2w + h of each sheet's bounding box), which is not
the used length; 219 of 270 created individuals were new, so duplicates are not the main cause. Two causes:
(1) the classic fitness does not measure what the strip result measures, (2) moves are local (adjacent
swaps at 10 %, crossover of near-identical parents that all descend from the area-sorted order) and with 8
or fewer rotations the rotation gene is ignored by the placement, so 100 evaluations explore a small
neighbourhood of one order. extendedSearch (length fitness, no duplicates, insert moves, per-part rule gene)
keeps improving: mao 78.76 (10 gen, median) / 79.76 (30) / 80.13 (100); dagli 85.57 (30) / 85.66 (100),
with the last improvements at generations 32 and 74: still slow, since the moves stay local.
Next: restarts from perturbed elites when the best has not changed for k generations, and block moves.

## extendedSearch in the interfaces (2026-12-25)

`tools/bench3dm/bench.py` (branch solver-bench): the call of Grasshopper with pairs, exact fit and tidy finish, 6 paired seeds, old and new
in turn, busy computer, processor time measured. Points of filled material, 95 % interval over the instances.

| test | instances | gain | interval | worst job | processor time |
|---|---|---|---|---|---|
| 10 generations | 23 for development | +0.99 | +0.45 to +1.68 | -0.34 | x1.02 |
| 6 generations | 18 quick ones | +1.07 | +0.40 to +2.01 | -0.34 | x1.02 |
| 30 generations | 18 | +0.88 | +0.50 to +1.30 | -0.34 | x1.03 |
| held-out, once | 16, hides3 without result | +0.40 | +0.17 to +0.68 | -0.25 | x1.00 |
| loose order | 18 | +0.50 | +0.03 to +1.13 | -1.09 | x0.99 |
| strict order | 18 | +0.50 | -0.11 to +1.28 | -1.55 | x1.01 |
| box placement | 18 | +0.01 | -1.87 to +1.49 | mao -13.1 | x1.02 |
| squeeze placement | 18 | +2.14 | +0.58 to +3.89 | marques -5.0 | x1.00 |

No sheet was saved or lost, the gain is a shorter last sheet or strip. Equal generations are equal processor time here. The core therefore sets
the option with gravity (the default of the components); the engine leaves it out with a strict order. Not measured: hides4 and hides3 give no result with either
search (over 40 minutes for one generation of hides4, over 15 for ten of hides3).

The `rotations` job: 24 seeds 1.349 -> 1.360 sheets, -0.42 points (s.e. 0.59), 10 better, 10 worse; 24 more jobs of its kind -0.19 (0.32). The
loss of 3 seeds was mostly chance. What is real: the fitness adds the lengths of ALL sheets, so a first sheet left short (906 to 923 of 1000)
beat a full one, and the last sheet was longer (409 instead of 358): 53 of 222 pairs of results were ranked against the sheets used.
REFUTED repair: only the last used sheet counts in the fitness. rotations +1.02 (0.54), but over the 8 jobs with several sheets, 12 seeds,
+0.17 points (-0.54 to +0.88), and 100 generated jobs +0.28 (0.26). Weight 0.1 or 0.3 for the full sheets, or 0.2 x height on the last: no better.

Few parts per sheet (2026-12-26, the few-parts jobs of `bench_jobs.py`): the search above was WORSE than the classic one, up to -3.4 points in the
median (few_strips_curved), at equal generations too. Cause: its fitness added the used widths of all sheets, so chance differences on full
sheets counted and the free height of the last sheet did not. Repair, `NestConfig::fitnessRest`: a sheet costs its area, and only the last used
sheet counts on top, by the smaller of used width and used height, as shares of the sheet. Nothing to tune; a strip is judged as before.
2.110 against it, 20 s of processor time, 5 seeds, 0 invalid layouts, no job with more sheets in the median:

| jobs | gain | interval |
|---|---|---|
| 10 strips | +1.02 | +0.54 to +1.54 |
| 14 with sheets | +1.79 | +0.93 to +2.85 |
| 9 with few parts per sheet | +0.75 | +0.11 to +1.60 |

Worst job in the median: hides1 -0.31. The benchmark uses nearly the same measure, so two others on the 23 jobs with sheets: largest free upright
rectangle +2.9 % of a sheet, sheets used -0.02 per layout. Adding the same share up over ALL sheets is worse on the few-parts jobs (+0.0 instead
of +0.7, 2 seeds). The repair refuted above, last sheet by its length only, is another one.

Only OpenNest2 itself has the wider search. `on_nest_exact_fit`, the few generations after Collision and Constructive, keeps the classic one of
2.110: on the held-out jobs one run of Collision ended with 49 of 51 parts instead of 51, and another job took 6 instead of 5 sheets in 2 of 5
runs, both from that step (Collision itself gave the same layout as before).

Same seed, same layout: 192 of 192 pairs with gravity. With box and squeeze one run in some hundred differs in the last digits (swim, same
fill), also between two runs of the old engine: an older defect, not looked into.

## Session 2026-12-25: Clipper2 2.0.1 and later repairs; Boost against Clipper2 (branch clipper2-update)

- Vendored: upstream commit 46f63917 (4 March 2026), files unchanged. Not the tag 2.0.1: its `FixSelfIntersects` can lose most of
  an area (upstream issues 1067 and 1122: 29655090 instead of 135974247; 1.4.0 and this commit give 135927332). `clipper.h` needs
  `clipper.triangulation.h`; its source file is not used and not copied, so no build file changes.
- Faults of 1.4.0 that are gone: endless memory use in a boolean operation (issues 975, 979), a crash with a PolyTree (1029), rings
  shrunk by more than their radius that come back (916; `small_rounds` in `core_test.py`).
- The default arc tolerance changed: chords of round offsets now lie up to 0.2 % of the distance inside the arc. Give the tolerance
  with every `JoinType::Round` (`tidy_layout.cpp` does now, the others did).
- Boost.Polygon 1.78 is the same as 1.93 but for two `const`. It runs in mode 0 (sheets and parts with holes) and in
  `nest_constructive` for the convex pieces of parts with holes; never in OpenNest2's normal mode.

## Session 2026-12-26: regular rows of many equal parts (branch regular-rows)

`regular_rows.h` finds the densest repeat of one part, or of a part and its half turn, from the no-fit polygons and fills a rectangle with it.
`stage_blocks.inc` offers such fills as blocks after the usual search and the pairs: whole sheets with the rest as a block too, then one full
sheet, 8 and 6 tenths of one, each for the least length and the least height. The search places the other parts and the single copies around them.

12 jobs with 24 to 96 equal parts, seeds 1 to 3, the present search with FOUR times the generations (as much processor time or more) against
rows with 10 generations. Fill of the used sheets, the last one up to a straight cut, in points: +5.6 in the mean of the jobs, 34 runs
better, 2 worse (at most 0.5, 24 brackets beside 16 other parts). 96 stool legs: 2 sheets instead of 3; 45 U with half turns: 1 instead of 2 in
two of three seeds. At equal generations a job takes two to four times as long.

- The density of the endless repeat says little about a sheet: stool legs 92 % in the plane, 64 % on the sheet, lost at the slanted ends.
- Each kind of offer was the best one on some job. The tidy finish made no layout longer.
- The sizes 7 and 4 tenths, tried first, were replaced after looking at these same jobs. So 12 fresh jobs (other shapes, sheets, distances; 36 to
  100 equal parts), 5 seeds, against 2.111 with about the same processor time or more: +4.8 points [2.8, 7.1], 51 of 60 runs better, 4 worse,
  one sheet instead of two on one job. No gain on long wedges (-0.5, worst run -2.3) and drops (+0.1).
- 24 development and 9 few-parts jobs, 5 seeds, the same generations: no job worse, 145 of 165 layouts the same, bins_trousers 3 sheets instead of
  4, stool_x10 +6.0. Nine jobs have rows and take 2 to 5 times as long. Give 2.111 that time as well and six of the nine are
  better without rows: swim -1.8, bins_swim -1.2, shirts -0.8, trousers -0.7, three_sheet_sizes -0.6 (4 seeds), shapes1 -0.1. bins_trousers (+13.8) and stool_x10 (+5.2) stay.
- So three rules, chosen on these jobs and the 24 above, by work and quality, never by the clock: rows only for a part whose copies cover a quarter
  of a sheet (of the used part of it when one sheet is enough); no further tries when the first two are both more than 1 % behind the usual
  layout; the fill of a whole sheet is computed once (it took more time than the searches). At about equal processor time, 5 seeds, median: bins_trousers
  +13.8, stool_x10 +5.4, shirts +0.6, three_sheet_sizes +0.3 (4 seeds), swim, shapes1 and bins_shirts 0.0, bins_swim -0.2, trousers -0.2.
- 12 more jobs, written before the rules and run once after them: 8 of equal parts +0.3 to +13.0 in the median, two of them on one sheet instead of two; of
  4 with many kinds three take the time and give the layout of 2.111, one takes 3.5 times as long for nothing (4 kinds of 10 curved parts).
- blobs10x4half, 3.5 times the time for nothing: its first two tries are level with the usual layout, as on stool_x10 and step36mix, which gain in
  the later ones. No early sign tells them apart, so it stays.

Sheets of other shapes and with holes. The repeat is laid over the sheet at the turns the part may have, the copies that fit stay, and the search
gets the sheet with these copies as holes for the other parts. With other parts in the job the blocks that can move follow, cut for the first sheet.
On rectangles the fixed rows were worse with mixed parts (up to -9.8 points), so there the blocks stay.
- 9 jobs to choose with, 5 seeds, against 2.111 with about the same processor time, median: +10.3 to 0.0, mean +3.3. 10 more, written before and run
  once: +15.3 round sheet, +11.5 sheet with a window (1.0 instead of 1.6 sheets), +2.4 to +6.5 on five, 0.0 on one, -1.3 and -1.9 on two with four kinds.
- Fixed rows on 8 and 6 tenths of a sheet were never the best try on 15 jobs, so they went: the same layouts in up to 30 % less time. Then 7 new
  mixed jobs, run once: 0.0 to +6.2 in the median, mean +1.8, none worse. The two that lost are at -1.1 and -1.3 (2.111 had 18 % more time there;
  with equal generations they are not worse).
- A round sheet of 1000 points took 30 s for one filling of rows. The free area now has at most about 100 points, always to the inside: 0.15 s.

Parts in the holes of parts that lie in rows. The stage that fills holes made a part of its own of every different filling, so 40 equal frames came
as many kinds of few copies and got no rows; and it compared lengths only, so a layout that saves height was refused. Now all copies of a frame
with the same open holes are one part, a hole that nothing left fits into counts as solid, and the share up to a straight cut is compared.
- 6 jobs to choose with: 40 triangles with a square in each +7.1 against the rows before, 30 arrows with bars +1.3, four the same. 5 new jobs, 5 seeds, run
  once, about the same processor time, median: +13.9 (one round sheet instead of two), +6.8, +3.5, +2.9, +2.3. Every small part that fits lies in a hole.

Rows in Constructive (`row_starts.hpp`): six greedy layouts whose sheets start with rows, before the constructions, 0.4 to 1 s in all. The layout
search goes on from the best. Turns are those the solver has, no free angle of the rows.
- 10 s, one thread, the same limit before and after. 21 jobs, 3 seeds: 19 better in the median, up to +12.5, 1 the same, boomer50 -1.3. 96 stool legs: 2 sheets instead of
  3. 22 jobs not used for it, 5 seeds: 11 better, +1.7 to +16.5, 11 the same in the median, none worse; blob60 and hookedbolt30mix on one sheet instead of two.
- Only five of the 24 development jobs get rows (strips never do). 10 s, median: stool_x10 +4.3 (5 seeds), bins_trousers +1.6 (17), bins_swim and
  three_sheet_sizes 0.0, bins_shirts -0.3 (17 seeds, mean -0.3, from -4.0 to +4.0: the clock decides more than the rows). The other 19 run the same code as before.

- Tried and left out: comparing the usual layout, pairs and rows after the tidy finish instead of before it. Another choice in 13 of 125 solves, on the
  benchmark jobs one run better by 0.07; 18 % more processor time. Only the best three, only with rows: 17 other jobs with rows and other parts, 5 seeds,
  +0.32 points in the mean against +0.13 for more generations in the same time, but from two jobs alone (+4.5 and +0.9), nothing on the others.
- Not done: a given order of the parts.

Rows after Collision (`exact_fit` in `nest_job.cpp`): the search of OpenNest2 that follows Collision ran only when parts were left out or a sheet could be
saved. Many equal parts now get three more generations of it with the rows, also when only the rest can grow. The better layout stays, so no job loses.
- 4000 rounds, 3 seeds, through `on_nest_solve`. 10 jobs with many equal parts: +2.15 points [+0.84, +3.73], no sheet more, 7 % more time; against Collision
  with more rounds in the same time +1.55 [+0.03, +3.21]. 23 other development jobs: 21 with the same layouts, shirts +0.37 and trousers +0.34.


## Several attempts (2026-12-26, `src/opennest_core/attempts.h`)

OpenNest2 as Grasshopper calls it, 32 development and few-parts jobs, points = filled share of the material used, against one solve of 10
generations with the same seed. Splits read off a table of single runs (8 seeds; starting orders 4 seeds):

| Work | Points | Processor time |
|---|---|---|
| 10 and 3 x 3, 10 and 4 x 5, 4 x 5 generations | +0.29, +0.44, +0.16 | 2.6, 3.6, 2.6 |
| 20 generations; 2 x 10 | +0.49; +0.45 | 1.7; 2.0 |
| 40 generations; 4 x 10 | +0.94; +0.84 | 3.2; 4.1 |
| 4 seeds of 5 generations, the best goes on to 20 | +0.94 | 5.3 |
| 3 x 10 from different orders of the parts instead of 3 seeds | +1.00 instead of +0.67 | 3.2 |

- Short attempts lose: the start of a solve costs as much as 2 to 8 generations, and the search is not done after 5.
- `attempts` 4 in the core, seeds 5 to 8: +1.31 [0.70, 2.19], 0 of 122 runs worse. 40 generations: +1.08, single runs up to 3.8 points worse
  (the reason is below). Without `few_strips_straight` (+12) both are equal: +0.96 and +0.91.
- Collision with 3 x 500 rounds against 1 x 1500 (21 jobs, 5 seeds): +0.85 at 3.1 times the time, +0.74 at 2.3 times. No difference.
- The same comparison in `on_nest_exact_fit` (the rest counts too): Collision +0.68 points in the mean of 105 runs (21 jobs, 5 seeds, 500 rounds), 25
  layouts changed, none worse. Constructive: 17 runs with 4 restarts, no layout changed.
- Three attempts, the default, against 2.111, seeds 1 to 5: +0.96 [+0.45, +1.69], 0 of 159 runs worse, 2.9 times the processor time.
- The no-fit polygons are shared by all searches of a solve (`NfpStore.h`): the same layouts, 10 % less time on jobs with several sheets (up to 23 %),
  2 to 4 % on most others. Computing them is only 3 to 15 % of a solve now; the rest is unions, differences and scores of the placement steps.
- Attempts at the same time, 4 cores of a busy computer, 7 jobs, 6 repeats: 1.7 times the clock time of one attempt, one after the other 2.5 times.
- Tried and left out: the fitness of the search by the largest rest on any sheet instead of the last one (15 jobs with several sheets, 8 seeds): +0.07
  [-0.31, +0.40] with 10 and +0.14 [-0.08, +0.38] with 40 generations, `few_strips_straight` 2 points worse. 40 generations were worse than 10
  in 8 of 120 runs, before in 10. The reason is the finish after the search: without it (`tidy` 0) 3 of 66 are worse, by 0.4 points at most. The best layout of the search
  is not always the best after the finish, and attempts are compared after it.
- The choice between the usual layout, the one with pairs and those with rows follows the same rule now (`layout_value.h`), before it was the length on the
  last sheet: 159 of 160 layouts the same, one 0.2 points better. Taken for one rule everywhere, not for the gain.
- With regular rows in the engine (core version 20), 32 jobs, seeds 1 to 5, three attempts against one: +0.84 [+0.33, +1.60], 0 of 160 runs worse, 2.4 times the
  processor time in total. The rows are tried only in the first attempt with a given order of the sheets (`NfpOptions.blocks` 2 in the others): 160 of 160 layouts the same
  as with rows in every attempt; `stool_x10` takes 8.6 instead of 14.2 s, `bins_shirts` 5.1 instead of 10.2 (one attempt: 5.4 and 3.6).
- Clock time there on 4 cores, 10 jobs, 5 repeats: 1.75 times that of one attempt, 2.2 one after the other. Jobs with rows 1.0 to 1.3, `gardeyn2` 2.9: there one attempt
  keeps the cores busy already.
- The short search after Collision, which ends by work now, with the comparison above: +0.76 points [+0.21, +1.51], 21 jobs, 5 seeds, 23 layouts changed, none worse.

## Few parts per sheet: which parts share a sheet (2026-12-26, `src/opennest_core/sheet_groups.h`)

`on_nest_solve` with `rotations` 0, 14 jobs (9 with few parts, 5 real ones), seeds 1 and 2, the same solve without and with the search:

| Solver | Sheets | Parts left out | Processor time |
|---|---|---|---|
| OpenNest2 | 222 -> 191 | 0 -> 0 | 29 -> 44 s |
| Collision | 226 -> 192 | 3 -> 0 | 80 -> 97 s |
| Constructive, default time | 216 -> 193 | 4 -> 0 | 24 -> 39 s |
| Constructive, 10 s given | 216 -> 198 | 4 -> 0 | 24 -> 14 s |

- The search ends by work (`GROUP_WORK`): in the median 15 s of one processor after OpenNest2 and Collision, one run in ten above 37 s, the longest 48 s. With 2e9
  instead of 5e9: 6 s, 192 and 198 sheets.
- OpenNest2 and Collision: no run of 56 worse than without. Constructive ends by the clock, so two solves differ: with the default time 2 of 42 runs had the
  same sheets and a rest up to 0.5 points smaller.
- A given time, Constructive, seeds 1 to 3: a quarter of it for the solve 298 sheets, a half 303, without the search 325. With the quarter 1 of 42 runs needed one
  sheet more (`few_marques`, 5 instead of 4), with the half none.
- Giving the second half of the search back to the solver when the first half saved nothing: no difference on these jobs, left out.
- With `rotations` -1 (steps of 90 degrees) parts are turned only so far, edges seldom meet and little is gained.
- Later: tries that fail, the check of a sheet and the lists count for the end of the search too, but for no choice within it. Before, with steps of
  90 degrees one search took 955 s and saved nothing; now 18 s for the whole nest. `GROUP_WORK` is 6e9 for that, and the search ends after 4e9 without
  less waiting: the longest such pause before a sheet was saved was 3.8e9. The 14 jobs with 2 seeds and 71 random jobs: 800 -> 799 sheets, none
  with more. The search alone on the random jobs: median 27 s, one in ten above 48 s, the longest 80 s, on a loaded computer.
- With more than 60 parts the work grows with them, up to twice as much. 120 parts, steps of 90 degrees, one run each: 59 sheets in 15 s without that,
  49 in 78 s with it and a list of places found again counted by what it costs; before the count of tries 46 sheets in 351 s. The pause of 4e9 does
  not grow: 130 parts that go one on a sheet take 34 to 56 s, with a longer pause up to 104 s.
- At the fewest sheets by area a tenth of the work goes into the rest of the last sheet: larger in 4 of these 99 nests, smaller in none.
- A short given time, 5 jobs, 2 seeds, whole time for the solve against a quarter: OpenNest2 with 4 s leaves out 0 against 1 part, Constructive with 4 s
  needs 55 against 57 sheets; with 6 s the quarter is as good or better for both. So below 5 s the solve gets all of it.

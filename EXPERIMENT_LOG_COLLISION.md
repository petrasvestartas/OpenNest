# Experiment log: collision solver (`src/nest_physics_cpp`) versus sparrow / jagua-rs

Branch `collision-sparrow-sync`, base `b4ac687`. Upstream compared: sparrow `07f8bf5` (2026-12-21) on
jagua-rs `v2.0.0` (`783a1f2`).

## Method

- Bench: `tools/bench3dm/strip_bench.py`. It drives the shipped C ABI (`np_nest`, `fit_mode 1`, one sheet much wider
  than the packing), so a run is one exploration + compression pass and the used width is the strip-packing
  objective. Density = total part area / (used width x strip height), in percent, higher is better.
- Width, overlap and containment are computed in the bench with shapely from the ORIGINAL outlines and the returned
  transforms. Nothing is taken from the solver's own report. A run is "clean" when no pair overlaps by more than
  1e-3 of the smaller part, nothing leaves the strip by more than 1e-3 of its height and every part is placed.
- Instances: sparrow's own `data/input` files (swim, shirts, fu, marques, trousers, jakobs1, jakobs2, mao, albano,
  dagli, shapes0, shapes1, blaz1, gardeyn2, gardeyn9), read in place, with the rotations each instance allows.
- **What a budget of N rounds really is.** With one sheet the driver gives the strip run 65 % of the budget in
  three passes and stops after the first pass whose layout fits the sheet (`solver/driver.hpp` `run_strip`,
  `greedy_fill`). The bench sheet always fits, so a nominal budget of N rounds is one pass of 0.65 N / 3 rounds:
  "12000" below means 2600 rounds actually run, "3000" means 650, "17300" 3748, "4200" 910. The same holds for
  time budgets (a 60 s run returns after 13 s). It is the same for every variant, so the comparisons are valid, but
  the budgets are short ones. `NP_STRIP_FULL_BUDGET=1` (added here, off by default) spends the whole budget.
- Outline accuracy is the same for all variants of one table unless the table says otherwise: the library's default
  cap, 1e-4 x the diagonal of the sheet (E13 lists the deviations actually present in the 15 instances).
- Budgets are relaxation rounds (`iter_mode 1`), not seconds: four other jobs share the machine, so wall time is
  not comparable between runs. CPU time is reported as a ratio only.
- Every (variant, instance, seed) runs in its own process, `NP_WORKERS=2`, one run at a time.
- Baseline = the library built from `b4ac687`. Paired comparison: same instance, same seed, same budget.
  "d.paired-mean" is the mean of (variant - baseline) over the seeds of one instance; the summary line is the mean
  of those per-instance means with its standard error over instances, and win/tie/loss counts single runs
  (tie = within 0.005 points).

Results marked "earlier run" were measured before the machine crashed on 2026-12-22 and are known only from the
session transcript; the raw files are gone. Everything else was measured after the crash and its raw CSV was kept
in the (untracked) scratch directory during the session.

## E1. Pair loss: depth proxy versus sparrow's area proxy  -> KEPT, default on (`NP_PAIR_LOSS=area`)

Hypothesis. The port replaced sparrow's pair loss `sqrt(area proxy + eps^2) x size penalty` by an own
"penetration depth" proxy: `(depth + eps^2) x sqrt(size penalty)`. That adds a squared length (`eps^2`,
eps = 1 % of the diameter) to a length, so the value depends on the document unit: for a part of diameter 500 mm
the constant is 25 while typical depths are a few mm, which flattens the loss; in metres it vanishes. The pair loss
is also a length^1.5 while the container loss is a length^2, so their balance shifts with the unit as well.
Three repairs were tried at the same budget:

| variant | what | mean of per-instance paired means (points) | win/tie/loss | CPU ratio |
|---|---|---|---|---|
| `noeps`  | depth proxy without the `eps^2` term            | +0.03 (s.e. 0.40) | 24/0/21 | 1.03 |
| `depthL` | depth proxy x full size penalty (length^2)      | +0.31 (s.e. 0.35) | 26/0/19 | 1.03 |
| `area`   | sparrow's loss (Algorithm 3 + 4 of the paper)   | **+1.43 (s.e. 0.40)** | **38/1/6** | 1.05 |

(earlier run: 15 instances x seeds 1-3, 12000 rounds, `NP_WORKERS=2`, two runs side by side.)

Decision at the time: `noeps` and `depthL` are not distinguishable from zero and were removed from the code
(failed, cause: the unit error is not what limits the depth proxy; its max-dominated aggregate gives the same loss
to very different overlaps). `area` was kept as a runtime switch. The confirmation with more seeds on the final
code is E6 below.

Side finding of this experiment: one `depthL` run (blaz1, seed 1) returned two parts lying exactly on top of each
other, reported feasible by the engine. That is defect B5 (containment of flush parts), fixed separately; it is not
caused by the loss.

## E2. Defect B5: the final compaction could put a part inside another  -> FIXED, default on (`NP_ROBUST_CONTAIN`)

Found through the bad run of E1. Traced on a rebuilt copy of that variant with a check before and after
`compact_left`: the optimiser's layout had no contained pair, the compaction produced one (a 2 x 2 square inside a
5 x 5 concave part, both resting on the strip's bottom edge, the square's bottom 4e-8 above the other's).

Cause. `brute_overlap` (`solver/driver.hpp`) tests edge pairs, then containment by asking whether vertex 0 of one
shape lies in the other. The point-in-polygon test compares with a tolerance (by design, as in jagua-rs) and calls a
point within a rounding error of an edge "outside". Two flush parts have exactly such a vertex 0. `compact_left`
bisects each slide with this test, and since "feasible at distance d" is not monotone in d, a midpoint can land
fully inside another part, where no edges cross.

A first explanation (the engine's bbox relation `almost_relation_to` being too strict) was wrong: the engine reports
the reproduced pair in both directions, and a sweep of 4000 flush placements found no pair it misses. The tolerance
added to `detect_containment_collision` on that assumption was removed again.

Fix. Probe containment with the pole of inaccessibility, as the engine does. Result on the reproducing run: same
density (76.8879), overlap 1.0 -> 0. Tests: `np_geom_test` `brute_missed`, `compaction_overlaps` (both fail with
`--old`). The base library is affected whenever `final_compact` is 1, which is what the Grasshopper component sends.

## E3. Defects B1: shape preparation (jagua-rs 2.0.0 #137, #138)  -> PORTED, default on (`NP_GEOM_FIXES`)

| defect | effect before | test (`np_geom_test`, fails with `--old`) |
|---|---|---|
| centroid from absolute coordinates | a unit square at (4096, 4096) got a centroid far off, so parts were not centred | `c.x == 4096.5` |
| convex hull sorted by x only | hull vertex with a shared x lost, diameter too small | diameter of a 5-gon = sqrt(200) |
| narrow-concavity area without the closing vertex | sign could flip: a shape was replaced by its own concavity; one-vertex notches never closed | `notch`, `spike` |
| pole search of one fixed depth, extra poles mandatory | thin parts dropped as "no pole found" | `build_part` of 1000 x 0.3 and 3000 x 1 |
| near-duplicate vertices | could collapse after centring and make the polygon invalid | `remove_short_edges` |

Deliberate difference: minimum edge length 1e-6 x diameter (upstream 1e-5), see ALGORITHM_COMPARISON.md row 16.

## E4. Defects B2 / B3: exact fit and unbounded start placement  -> FIXED, default on (`NP_EXACT_FIT`)

- B2: a part exactly as tall as the strip had an empty sample range (`start >= end`) and could not be placed
  (sparrow #159 accepts equal ends). The range is now closed, a range that is negative by a rounding error counts as
  one candidate, and a strip with such a part gets 4e-6 of its height as headroom, because the engine counts
  touching the strip edge as a collision. Open point: a part in such a strip can therefore end up to 4e-6 x height
  (8 um on a 2000 mm sheet) outside the sheet; this is inside the engine's own bounds tolerance (1e-4 relative) but
  not inside a validator that allows 1e-6 absolute.
- "Too tall" was decided from the bbox height sampled over all angles, also for parts with a fixed rotation; such a
  part went into the strip and the whole nest failed. The sampler's own answer is used now (`fits_strip_height`).
- B3: `InitialPlacer::place_item` widened the strip by 20 % and recursed, without bound, when no placement was
  found; a part that fits at no width overflowed the stack. It now stops at sparrow's limit (2 x the summed
  diameters), counted from the right end of the last keep-out, and throws.
  Failed first version: the limit without the keep-out term (max of 2 x diameters and 8 x the start width) aborted
  `np_bench --fit=3 --seed=111`: fit_mode 3 packs into a band by blocking the rest of the sheet with a keep-out as
  long as the sheet, so a part taller than the band is legitimately placed right of it. Caught by the dump gates.
  Test: `placement_limit`.

## E5. ABI edge cases, base library versus new (each case its own process, 20 s timeout)

Two parts on one 2000 x 1000 sheet, 1000 rounds; "placed a/b" and the engine's own unplaced count.

| case | base | new |
|---|---|---|
| fixed-rotation 400 x 1000 part (exactly the sheet height) + a 300 x 500 part | 0/2 placed, reports 0 unplaced | 2/2 placed |
| 1000 x 1000 square, free rotation, + a 300 x 500 part | 0/2 placed, reports 0 unplaced | 2/2 placed |
| fixed-rotation part 0.05 % too tall (1000.5) + a 300 x 500 part | 0/2 placed, reports 0 unplaced | 1/2 placed, reports 1 unplaced |
| fixed-rotation part 1500 tall + a 300 x 500 part | 0/2 placed, reports 0 unplaced | 1/2 placed, reports 1 unplaced |
| fixed-rotation 1200 x 700 part + a 300 x 500 part (control) | 2/2 | 2/2, same layout |
| strip 1000 x 0.3 + a 300 x 500 part | strip dropped ("no pole found"), 1/2 | 2/2 |
| strip 1500 x 0.02 + a 300 x 500 part | strip dropped, 1/2 | 2/2 |
| outline with two vertices 1e-5 apart, far from the origin (control) | 2/2 | 2/2, same layout |
| four L parts at (1e5, 2e5) on a 100 x 100 sheet (control) | 4/4 | 4/4 |

In the first four cases the base library returns nothing at all and does not say so: one part the sampler cannot
place made the start placement fail for the whole strip.

## E6. Deciding A/B: base versus bug fixes only versus new defaults

15 instances x seeds 1-5, 12000 rounds, `NP_WORKERS=2`, one run at a time, measured after the crash on the final
code (build `n4` = commit `940019b`). `fixes` = new library with `NP_PAIR_LOSS=depth` (every fix on, old loss);
`new` = new library with its defaults.

```
== fixes vs base (density %, higher is better)
instance         n      min  median     max   d.median  d.paired-mean  win/tie/loss  cpu ratio
swim             5    71.36   71.96   72.77      -0.02          -0.24    2/0/3          1.13
shirts           5    83.36   84.40   85.22      +0.20          +0.13    2/0/3          1.02
fu               5    86.97   89.05   89.05      +0.86          +0.17    1/4/0          1.11
marques          5    87.08   87.56   88.52      +0.00          +0.00    0/5/0          1.02
trousers         5    86.49   87.57   88.38      +0.00          +0.00    0/5/0          0.99
jakobs1          5    81.98   83.20   83.49      +0.44          +0.58    5/0/0          1.09
jakobs2          5    75.57   75.95   79.90      -0.09          -0.08    1/3/1          1.00
mao              5    79.51   80.04   80.67      -0.33          -0.46    2/0/3          0.99
albano           5    83.00   84.29   84.69      +0.49          +0.29    2/3/0          0.98
dagli            5    81.28   81.75   82.52      -0.53          -0.36    1/1/3          0.98
shapes0          5    60.45   61.15   62.97      +0.00          +0.00    0/5/0          1.02
shapes1          5    65.60   66.68   67.61      +0.00          +0.00    0/5/0          0.98
blaz1            5    74.95   75.95   78.47      +0.00          +0.00    0/5/0          0.99
gardeyn2         5    78.59   79.78   81.48      +1.99          +1.91    5/0/0          1.02
gardeyn9         5    81.40   81.79   83.46      -0.56          -0.10    2/0/3          0.92
ALL              75  mean of per-instance paired means +0.123 (s.e. over instances 0.143), win/tie/loss 23/36/16, cpu ratio (geomean) 1.014

== new vs base (density %, higher is better)
instance         n      min  median     max   d.median  d.paired-mean  win/tie/loss  cpu ratio
swim             5    71.61   72.31   73.43      +0.34          +0.03    1/0/4          0.79
shirts           5    85.29   85.82   86.18      +1.62          +1.57    5/0/0          0.79
fu               5    87.26   88.11   89.05      -0.08          +0.20    2/1/2          0.61
marques          5    86.85   87.83   88.48      +0.27          -0.03    3/0/2          0.60
trousers         5    86.89   87.89   88.50      +0.32          +0.40    4/0/1          0.71
jakobs1          5    82.54   84.77   86.44      +2.01          +2.07    4/0/1          0.67
jakobs2          5    76.55   77.18   80.41      +1.14          +0.88    4/0/1          0.71
mao              5    79.70   80.72   81.82      +0.35          +0.15    3/0/2          0.68
albano           5    85.26   85.79   86.40      +1.98          +1.99    5/0/0          0.98
dagli            5    82.97   83.68   84.98      +1.39          +1.52    5/0/0          0.73
shapes0          5    62.36   63.31   63.74      +2.16          +1.71    4/0/1          0.93
shapes1          5    68.37   68.84   69.70      +2.16          +2.32    5/0/0          0.81
blaz1            5    77.27   77.80   79.76      +1.85          +1.82    5/0/0          0.71
gardeyn2         5    82.42   83.98   85.19      +6.19          +5.85    5/0/0          0.82
gardeyn9         5    82.06   83.15   83.48      +0.81          +0.71    4/0/1          0.80
ALL              75  mean of per-instance paired means +1.413 (s.e. over instances 0.381), win/tie/loss 59/1/15, cpu ratio (geomean) 0.749

independent check: 225/225 runs clean
```

Decision: the area loss is the default. Its paired mean is positive on 14 of 15 instances (swim +0.03 is not
distinguishable from zero) and -0.03 on marques, and it also needs about a quarter less CPU per round than the base (the rewritten area proxy
vectorises; the depth proxy keeps a running maximum and does not). The fixes alone are neutral on these instances
(+0.12 +- 0.14), as expected: none of these instances contains a part that triggered a defect, apart from blaz1 in E1.

Losses, single runs: 15 of 75 (`new` below base), largest on swim (4 of 5 seeds below base, mean +0.03) and one
seed each of trousers, jakobs1, jakobs2, shapes0, gardeyn9, two each of fu, marques, mao.

## Gates (rerun on the final build, after E13 and E14)

- `np_geom_test`: all passed; with `--old` 22 checks fail (each is one of the defects above).
- `tools/opennest_job_defects.py`: 7 of 7 cases pass; `../wt_validation/tools/validation/engine_defects.py`: 6 of 6 fixed.
- Dump gate A (`NP_LEGACY=1` on both libraries): 12 of 12 np_bench layouts byte-identical.
- Dump gate B (base defaults against the new library with `NP_GEOM_FIXES=0 NP_EXACT_FIT=0 NP_LOSS_GUARD=0
  NP_ROBUST_CONTAIN=0 NP_PAIR_LOSS=depth NP_SIMPL_SYM=0 NP_POST_FIXES=0 NP_TIME_BUDGET_TOTAL=0`): 12 of 12
  byte-identical.
- Gate C (new defaults on the same 12 cases): every run exits 0 (the engine's self-report agrees with the harness)
  with the same verdict class as the base. Parts placed in the eight cases with more parts than room, base -> new:
  27 -> 27, 24 -> 26, 18 -> 21, 10 -> 12, 4 -> 9, 19 -> 22, 12 -> 16 (modes 0 and 1, mostly the leftover pass of
  E14), 21 -> 19 (mode 2, at utilisation 82.9 -> 86.3 %) and 20 -> 21 (mode 3). Single seed each.

The 12 cases: mixed / ell / c / varied / rect parts on 3-4 sheets, frames with holes (`--holes=2`), clearance 4,
two sheet sizes, `--fit=1`, `--fit=2`, `--fit=3`, scale 0.001, sheet keep-outs; 2000 rounds, seeds 100-111.

## E10. Multi-sheet (fit_mode 0, greedy sheets), base versus new defaults  -> neutral, no decision rests on it

np_bench through the C ABI, 6 synthetic part sets on 1000 x 1000 sheets with enough sheets for every part, seeds
201-205, 2000 rounds, `NP_WORKERS=2`; np_bench exits 0 only when the engine's self-report agrees with its own
overlap and bounds check. "width" is the sum of the used widths of all sheets.

```
runs 60 not clean / rc!=0: 0

new vs base: sheets used and total used width (lower is better)
  mixed30    n=5 sheets base 25 new 24 | width base median   4146.3 new   4239.2 | paired width change % min -6.25 median -0.33 max +9.05 | better/same/worse 3/0/2
  ell30      n=5 sheets base 20 new 20 | width base median   3209.3 new   3267.0 | paired width change % min -7.77 median -3.84 max +11.13 | better/same/worse 3/0/2
  c20        n=5 sheets base 15 new 15 | width base median   2432.8 new   2475.5 | paired width change % min -15.94 median -0.82 max +14.95 | better/same/worse 3/0/2
  varied30   n=5 sheets base 25 new 25 | width base median   4294.5 new   4279.2 | paired width change % min -3.60 median -0.77 max +1.79 | better/same/worse 3/0/2
  u24        n=5 sheets base 16 new 16 | width base median   2489.5 new   2519.4 | paired width change % min -3.56 median -0.61 max +7.45 | better/same/worse 3/0/2
  mixedcl    n=5 sheets base 20 new 20 | width base median   3414.9 new   3226.0 | paired width change % min -9.88 median -4.05 max +8.53 | better/same/worse 4/0/1
  ALL better/same/worse 19/0/11
```

All 60 runs clean. One sheet fewer in one run (121 -> 120 sheets in total), used width better in 19 and worse in
11 of 30 pairs, with single-pair swings of +-15 % in both directions: at this budget the sheet-by-sheet driver is
dominated by which parts happen to spill to the next sheet, and 5 seeds cannot separate the two losses. So the
strip result (E6) is what supports the default; this experiment only shows that the multi-sheet path is not hurt.

## E7. Separator limits and pole count on top of the new loss  -> NOT ADOPTED

Same bench, seeds 1-3, 12000 rounds, against the new defaults.

| variant | mean of per-instance paired means | win/tie/loss | CPU ratio | verdict |
|---|---|---|---|---|
| `NP_EXPL_STRIKES=3 NP_EXPL_NOIMPR=200` (sparrow's limits; ours are 2 / 50) | +0.21 (s.e. 0.21) | 25/1/19 | 1.14 | not distinguishable from zero and 14 % more CPU: keep 2 / 50 |
| `NP_POLES=64` (sparrow's first pole limit; hosts pass 48) | +0.31 (s.e. 0.12) | 29/0/16 | 1.28 | a small gain that costs more CPU than it returns; `pole_max` stays the host's parameter |

Per instance (paired mean, points) strikes 3 x 200: swim +1.08, shirts -0.19, fu -0.28, marques +0.06, trousers +0.11,
jakobs1 -1.17, jakobs2 +0.96, mao +0.45, albano -0.13, dagli -0.86, shapes0 +1.13, shapes1 +1.81, blaz1 -0.44,
gardeyn2 +0.57, gardeyn9 -0.01. Poles 64: swim +0.63, shirts -0.08, fu +0.09, marques +0.38, trousers +0.48,
jakobs1 -0.26, jakobs2 -0.65, mao +1.34, albano +0.18, dagli +0.35, shapes0 +0.54, shapes1 +0.75, blaz1 +0.32,
gardeyn2 +0.04, gardeyn9 +0.46. All 90 runs clean.

Not re-measured: `NP_MIN_WIDTH_STOP`, `NP_CD_THRESHOLD` (speed only; CPU ratios taken on a machine shared with four
other jobs are too noisy for a few-percent effect).

## E8. The same instances scaled x100 (unit dependence)  -> inconclusive for the loss, but a second B5 case

6 instances x seeds 1-3, 12000 rounds, coordinates multiplied by 100. New against base: +0.77 points (s.e. 0.64),
12 wins / 6 losses (fu -0.91, jakobs1 +0.44, dagli -0.69, shapes0 +1.21, blaz1 +1.15, marques +3.42). Too few
instances to say whether the gap differs from the unscaled one; that the old pair loss is not scale-invariant is
shown directly by `np_geom_test loss` (the new loss scales exactly with the square of the unit, the old one fails
that check).

Unplanned result: the BASE library returned dagli seed 1 with two parts completely on top of each other
(independent check: overlap 100 % of the smaller part). This is defect B5 in the unmodified library with its
default loss, so it is not an artefact of the experimental variant in which it was first seen. The new library is
clean in all 18 runs.

## E11. Contact ("touching") candidate poses  -> NOT ADOPTED, code removed

Source: research plan `research/sota_2026/collision.md` item 1 (branch `sota-research`), after Fornlund, "Dunnock"
(arXiv:2612.29492), which adds candidate poses that touch another part at a vertex of the pair's no-fit polygon.
This engine has no no-fit polygons, so two stand-ins were tried, 16 extra samples per search, on top of the new
defaults, seeds 1-3:

| variant | nominal 12000 rounds | nominal 3000 rounds |
|---|---|---|
| v1 (the research prototype): random vertex of the moving part on a random vertex of a random other part, random allowed rotation | +0.07 (s.e. 0.16), 25/0/20, CPU 1.07 | +0.48 (s.e. 0.28), 29/0/16, CPU 1.04 |
| v2 (mine): targets only among the parts near the current pose, half of the samples at the current rotation, pose nudged 0.1 % of the diameter away from the contact, plus the four wall contacts | +0.30 (s.e. 0.18), 28/0/17, CPU 1.17 | +0.03 (s.e. 0.14), 23/2/20, CPU 0.96 |

Neither is distinguishable from zero at both budgets, and v2's better case costs 17 % more CPU. The research agent
measured the same for v1 at equal time (16 and 32 samples). Cause, as far as the data shows: the coordinate
descent that follows every search already slides the best three samples into contact, so vertex-on-vertex poses
add candidates of a kind the search reaches anyway; real no-fit-polygon vertices would be different candidates
(edge-on-edge fits), but need NFPs. The switch `NP_CONTACT_SAMPLES` was not taken over into this branch.

## E13. Outline accuracy  -> two-sided cap, default on (`NP_SIMPL_SYM`)

Rule: the collision outline must keep the real shape, concave features included. What the library does: parts,
sheets and keep-outs all pass through `SourceShape::convert_to_internal` (`geometry/shape.hpp`), which simplifies
within 0.1 % of the area, closes "narrow" concavities (mouth up to 1 % of the diameter, up to 1 % of the area) and
then enforces a cap in model units, by default 1e-4 x the diagonal of the first sheet (0.63 mm on 6000 x 2000),
`NP_SIMPL_MAXDEV` to set it; the cap is off only under `NP_LEGACY=1`.

Defect found. The cap measured one direction only: from the collision outline to the drawn one. The straight edge
that closes a notch of width w is never farther than w / 2 from the notch walls, so a notch narrower than twice
the cap was closed however deep it was. Test `np_geom_test outline`: a 3000 x 1500 plate with a notch 1 wide and
400 deep and a 0.8 x 300 strip. With the one-sided cap (`--old`) the notch is gone and the strip cannot be put in
it; with the cap measured in both directions the notch survives and the strip lies in it without a collision.
With the two-sided cap no feature deeper than the cap can disappear, whatever parts the job has (this is stricter
than "only close a notch no part can enter" and needs no knowledge of the other parts). A dent shallower than the
cap may still be closed (tested).

Outline deviation of the 15 benchmark instances (`NP_SIMPL_REPORT=1`, bench sheet; "lost depth" = largest distance
from the drawn outline to the collision outline, i.e. the deepest feature that is missing):

| instance | vertices drawn -> used | largest deviation | largest lost depth, one-sided cap | two-sided cap | cap |
|---|---|---|---|---|---|
| swim | 960 -> 945 | 0.772 | 0.772 | 0.772 | 1.787 |
| gardeyn2 | 3888 -> 1762 (two-sided: 1908) | 12.52 | 20.25 (1 part over the cap) | 14.70 | 14.92 |
| gardeyn9 | 5318 -> 5233 (two-sided: 5272) | 0.023 (two-sided: 0.015) | 0.065 (6 parts over the cap) | 0.020 | 0.021 |
| the other 12 | unchanged | < 0.0003 | < 0.0003 | < 0.0003 | 0.006 - 3.3 |

Units are those of the instance files (gardeyn2 parts are thousands of units across; swim parts are hundreds).
No part of any instance is reduced to a box or loses an arm; the closed notches are the 1 + 6 parts above, and
with the two-sided cap there are none. The bench sheet is about three times longer than the packing, so its cap
is looser than a real sheet's would be; 12 instances are used exactly as drawn anyway.

Pole coverage of concave parts (rule 3). `np_geom_test outline`: a comb with three teeth of 12 x 60; 78 % to 82 %
of each tooth's area lies inside a pole, the pair loss of a square on a tooth grows with the depth of the overlap,
and a square between two teeth is not a collision. Whether two parts collide is always decided on the edges of the
collision outline (`geometry/collision_engine.hpp`, `solver/driver.hpp` `brute_overlap`); poles only grade a
collision that the edges have found.

## E12. Coarse-to-fine strip shrink (`NP_EXPL_STEP0`)  -> KEPT as a switch, default off; pays only at short budgets

Source: research plan item 2 and its prototype (branch `sota-research`), after Fornlund, "Dunnock"
(arXiv:2612.29492: cut 4 %, halve on failure down to 0.2 %) and Umetani and Murakami (arXiv:2104.04525: shrink 2 %
on success). sparrow shrinks the strip by a flat 0.1 % per success. With `NP_EXPL_STEP0=0.02` exploration starts
at 2 %, keeps the step while separation succeeds, halves it on each failure (restarting from the best feasible
layout) and continues as before once it is back at 0.1 %.

15 instances x seeds 1-5, final build, all runs clean. A round costs more CPU with the switch on (the strip is
tighter, so more parts collide per round), so each row has an equal-CPU control: the new defaults given 1.4 x the
rounds.

| nominal budget (rounds really run) | step0 vs new defaults, equal rounds | step0 vs new defaults with 1.4 x the rounds (CPU ratio) |
|---|---|---|
| 3000 (650) | +2.55 (s.e. 0.29), 71 wins / 4 losses, CPU 1.41 | **+1.38 (s.e. 0.27), 56 / 18** (CPU 1.08) |
| 12000 (2600) | +0.77 (s.e. 0.17), 52 / 22, CPU 1.35 | +0.05 (s.e. 0.11), 41 / 33 (CPU 0.92) |

Per instance at equal CPU, short budget: swim +2.29, shirts +1.13, fu +1.42, marques +0.12, trousers +1.47,
jakobs1 -0.18, jakobs2 +1.61, mao +1.32, albano +0.81, dagli +1.12, shapes0 +2.43, shapes1 +4.03, blaz1 +0.96,
gardeyn2 +1.84, gardeyn9 +0.32. Medium budget: swim +0.71, shirts -0.05, fu -0.53, marques +0.03, trousers -0.16,
jakobs1 +0.46, jakobs2 +0.32, mao +0.06, albano -0.16, dagli -0.56, shapes0 -0.40, shapes1 +0.98, blaz1 +0.08,
gardeyn2 +0.25, gardeyn9 -0.34. A 4 % first step (seeds 1-3, short budget) was not better than 2 %
(+1.19, s.e. 0.44, at CPU 1.08 against the same control).

Reading: the switch reaches a given density sooner and is level once the run is long enough for the flat step to
arrive there too; it was never measurably worse. This agrees with the research agent's result (no gain at equal
time in 60 s runs) and adds that below about a thousand rounds per pass the gain is real. Not made the default
here because with iteration budgets, which the Grasshopper component uses, it makes every run about 35 % longer,
and its effect on multi-sheet jobs has not been measured yet (see "What remains" in the report).

Invalid layouts. The research agent found a part lying inside another with `NP_EXPL_STEP0=0.04` (shirts, seed 3,
3000 rounds). Reproduced with its own harness and validator on this branch's library with all 2026-12 switches off:
invalid (overlap). With `NP_ROBUST_CONTAIN=1` as the only change: valid, same density 81.2218. With the new
defaults: valid. So this is defect B5 (E2), and the larger step only makes it reachable. Its second case (dagli,
90 s time budget) is not reproducible by seed; the base library also returned B5 layouts with default settings in
this session (dagli seed 1 at x100 scale in E8; fu seed 2 at the short budget in the table below), and the new
library returned none in the 1173 strip runs of this log.

## E6b. Deciding A/B repeated on the final build, and at a short budget

Same method as E6, seeds 1-5. "new" here includes the two-sided outline cap (E13), which changes the outlines of
gardeyn2 (1 part) and gardeyn9 (6 parts) only; the other 13 instances are byte-identical to E6.

| nominal budget (rounds really run) | new vs base | win/tie/loss | CPU ratio | clean runs |
|---|---|---|---|---|
| 12000 (2600) | +1.43 (s.e. 0.38) | 60/1/14 | 0.76 | 75/75 new, 75/75 base |
| 3000 (650) | +1.19 (s.e. 0.34) | 60/0/15 | 0.94 | 75/75 new, 74/75 base (fu seed 2: one part inside another) |

Per instance at the short budget: swim -0.83 (1 win, 4 losses), shirts +1.90, fu -0.64, marques +0.38,
trousers +0.80, jakobs1 +2.38, jakobs2 +1.67, mao -0.33, albano -0.22, dagli +1.14, shapes0 +2.10, shapes1 +3.02,
blaz1 +1.60, gardeyn2 +3.60, gardeyn9 +1.30. At 12000: as in E6 except gardeyn2 +5.92 and gardeyn9 +0.82.
With the same outlines on both sides (`NP_SIMPL_SYM=0`): gardeyn2 +5.85, gardeyn9 +0.71, i.e. the outline change
is not what the gain comes from.

Losses to keep in mind: swim (the instance with the most vertices per part, free rotation) is level at the medium
budget and worse at the short one; fu, mao and albano are within noise at both.

## E14. Defects reported by the validation agent  -> FIXED

Reproduced with `../wt_validation/tools/validation/engine_defects.py` (branch `independent-validation`): all six
open on the base binary, all six fixed on this branch. Own regression jobs: `tools/opennest_job_defects.py`
(seven cases, 24 solves; on the base binary five cases fail and `limited_rotation` passes).

| defect | cause | fix | test |
|---|---|---|---|
| cavity_rotation, gap_rotation | `fill_cavities`, `precompute_hole_pairs` and `fill_sheet_gaps` tried 16 / 24 equal angles for every part | they take the part's permitted angles (`post_pass_angles`, `nest_physics_capi.cpp`) | `cavity_rotation`, `gap_rotation`, `limited_rotation` |
| metre_grid | `opennest_job.cpp` `grid_scale`: Clipper grid fixed at 1e-4 units | grid = 1e-12 x the largest coordinate | `metre_grid` (stars and rectangles in metres, 0.1 mm spacing) |
| fixed_too_tall | part height tested over all rotations, then unbounded strip growth | fixed earlier on this branch (B2 / B3, `too_tall`, E4) | `fixed_too_tall`, `np_geom_test placement_limit` |
| corner_demotion | a sheet that grows (margin < spacing / 2) was offset with round joins and lost its corners | mitred joins when a free region grows (`offset_ring`) | `corner_demotion` |
| false "not clean" | `real_overlap` fell back to the strict test (touching = overlap) as soon as ONE of the two parts could not be shrunk | one shrunk copy is enough; strict only when both fail (`solver/contact_skin.hpp`) | `np_geom_test contact_skin` |
| space_left | parts without a sheet were never tried again | `place_leftovers`: after the last pass, every unplaced part is tried on the used sheets and then on the unused ones, verified moves only | `space_left`, `corner_demotion` |

Seventh defect, found while reading the offsets and confirmed by a test before fixing (`hole_corner`: a 300 x 300
sheet with a square hole, margin 1, spacing 10; on 6 of 6 seeds a part stood 0.95 to 0.98 from the hole, and the
engine reported nothing): with margin < spacing / 2 a sheet hole is made smaller by e = spacing / 2 - margin, and
shrinking then growing a region rounds its convex corners, so a part may stand up to 0.41 e (right angle) closer
to the corner than the margin. `opennest_job.cpp` `safe_shrink_fraction` now reduces the shrink until every vertex
of the original ring is within e of the shrunk ring; the same is applied to inner corners of a sheet outline
(`notch_corner`). A shrunk keep-out that falls apart keeps all its pieces (only the largest was kept).

The rotation fix, the one-sided skin and the leftover pass are switched by `NP_POST_FIXES` (default on, off under
`NP_LEGACY=1`). Speed: `brute_overlap` now skips edges that cannot reach the other part's bounding box
(`np_geom_test contact_skin` compares it with the plain double loop on 4000 random pairs: same answer).
Time budgets (`NP_TIME_BUDGET_TOTAL`, default on, time mode only): the search gets 90 % of the user's limit and the
passes after it stop looking for further moves when the limit is reached (each committed move is verified, and
the removal of invalid placements and the final verification always run). `greedy_fill` (mode 0) gave sheet 0 65 %
and every further sheet 25 % of the budget; it now divides the time that is left over the sheets still expected.
Mode 2: the group tests of `bin_driver.hpp` had a wall cap of 120 s whatever the budget; in time mode the cap is
now their share (25 %) of the budget; exploration and compression already summed to the budget. Mode 3
(`group_fill.hpp`) already had a deadline; not changed. Iteration budgets are unchanged in all modes, because
they are the unit the hosts and the byte-identity gates are calibrated on. Measured run times: see E16.

## E15. Not published

Results on a private job; they stay outside the repository.

## E16. Time limit: wall time of a 10 s budget  -> mode 0 within the limit, modes 2 and 3 NOT yet

One synthetic job (60 parts, 6 sheets of 1500 x 1000, spacing 4, margin 5) through `opennest_job`, time budget
10 s, `NP_WORKERS=2`, one run each, layouts checked with `tools/opennest_job_check.py` (all valid, 60 of 60 placed).

| mode | before (commit fc1849c) | with the time-limit changes |
|---|---|---|
| 0, sheet by sheet | 10.6 s | 8.2 s |
| 2, global bin pack | 22.1 s | 18.8 s |
| 3, group and fill | 38.2 s | 33.8 s |

Mode 0 now ends inside the limit. Modes 2 and 3 still take 1.9 and 3.4 times the limit: the cap on the group tests
and the deadline of the passes after the nest remove only a few seconds, so the time goes elsewhere in
`bin_driver.hpp` / `group_fill.hpp`. Where was not found in this session (failed attempt, cause unknown); open.

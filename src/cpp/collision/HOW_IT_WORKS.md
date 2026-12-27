# nest_physics

Paths without a folder in front are in `src/cpp/collision`.

2D irregular nesting — packs polygon parts into fixed-size sheets without overlaps.

## Architecture

One translation unit (`nest_physics_capi.cpp`) includes everything; the solver itself is header-only. The search is
a C++ port of [sparrow](https://github.com/JeroenGar/sparrow) on the collision engine of
[jagua-rs](https://github.com/JeroenGar/jagua-rs) (both by Jeroen Gardeyn, see `CREDITS.md`); the drivers for
several sheets, the passes after the nest and the checks are our own.

### Data flow of one `np_nest` call

```
host arrays (double) ──► nest              jobs drawn in metres or inches are enlarged (solver/job/enlarged_job.hpp)
                          └► solve_steps   every step below, in order (solver/job/solve_job.hpp)
 1 prepare    build_part (solver/driver.hpp): clean ring ► Polygon ► simplified collision outline
              (geometry/shape_ops.hpp) ► inner circles "poles" (geometry/polygon.hpp, surrogate.hpp).
              Equal outlines are prepared once.
 2 drive      fit 0/1  greedy_fill / prio_fill_one  (solver/driver.hpp)      strip by strip, cut at the sheet width
              fit 2    bin_pack_columns             (solver/bin_driver.hpp)  all sheets as columns of one strip
              fit 3    group_fill                   (solver/group_fill.hpp)  plate groups, then fit 2 or 0 as a rival
              np_nest_multi  multi_sheet            (solver/multi_sheet.hpp) search at a fixed number of sheets
 3 strip run  run_strip ► optimize (solver/optimizer.hpp):
              InitialPlacer (first fit, large parts first) ► exploration_phase (shrink the strip, Relaxer removes
              the overlaps, keep every width that worked) ► compression_phase (small shrinks of the best one)
 4 relax      Relaxer: each round every worker copy moves the colliding parts to their best sampled pose
              (solver/sampler.hpp, evaluator.hpp), the best copy of the round wins, pair weights grow where
              overlaps stay (OverlapTracker, solver/overlap.hpp)
 5 collide    CollisionEngine (geometry/collision_engine.hpp): quadtree of outline edges (quadtree.hpp) for
              "does this pose hit anything", pole sums for "how much" (overlap.hpp). Neighbours
              (solver/neighbours.hpp) answers most poses before that, with the same result
 6 passes     compact_left, fill_cavities, fill_sheet_gaps, place_leftovers, drop_invalid_placements,
              verify_layout (solver/passes/, exact tests on the outlines: brute_overlap, contact_skin.hpp)
 7 report     one rigid transform per part in the frame of its sheet; np_last_quality, np_last_prio
```

### Files

| Folder | Files | Purpose |
| --- | --- | --- |
| `geometry/` | `common`, `primitives`, `transform`, `convex_hull`, `polygon`, `surrogate`, `shape`, `shape_ops` | numbers with tolerance, points, edges, circles, polygons, their simplification and inner circles |
| `geometry/` | `quadtree`, `obstacle`, `collision_engine`, `slotmap` | the collision engine: what is on the strip and what a pose would hit |
| `geometry/` | `scene`, `strip_packing` | parts, layout, snapshot, the strip problem (place, remove, change width, save, restore) |
| `geometry/` | `counters` | operation counters, only in builds with `-DNP_COUNTERS` |
| `solver/` | `environment`, `constants`, `config`, `rng`, `util` | reading switches, tuning constants with their reasons, configuration tree, random numbers, stop tests and globals of a solve |
| `geometry/` | `simd4` | four floats at a time: SSE2, NEON or plain code |
| `solver/` | `overlap`, `evaluator`, `sampler` | the loss of a pair, scoring of a tried pose, where poses are tried |
| `solver/` | `neighbours` | decides most tried poses from flat arrays, before the quadtree is asked |
| `solver/` | `optimizer` | first placement, worker pool, Relaxer, exploration and compression |
| `solver/` | `driver`, `bin_driver`, `group_fill`, `multi_sheet` | one driver per Fit mode (see data flow) |
| `solver/` | `sheet_map` | quick answer to "does this place clash" for the gap searches |
| `solver/` | `contact_skin` | touching or overlapping: the tolerance of the final check |
| `solver/passes/` | `fill_cavities`, `hole_pairs`, `fill_gaps`, `drop_invalid`, `verify_layout` | what happens to a layout after the nest, and the final check |
| `solver/passes/` | `grid_search`, `pass_limits`, `sheet_set`, `off_sheet`, `verdict`, `test_seams` | what the passes share |
| `solver/job/` | `nest_input`, `outlines`, `settings`, `switches` | the job as the host gives it, and the choices it makes |
| `solver/job/` | `prepare_parts`, `prepare_sheets`, `search_list` | what the solver works on |
| `solver/job/` | `search`, `finish`, `solve_job` | one solve: the driver and its starts, what follows, all steps in order |
| `solver/job/` | `enlarged_job`, `live_preview`, `insert_parts`, `search_legs` | jobs in small units, `np_poll_layout`, `np_nest_warm_one`, `np_nest_multi` |
| `bench/` | `np_geom_test`, `np_speed_equiv_test`, `np_bench`, `np_prof` | tests and measuring tools, not part of the library |

### What always holds

- **The C interface only grows.** No function, field, default or meaning of `nest_physics_capi.h` changes;
  `tools/api_test` compares it with the C# declarations.
- **No exception leaves a thread or an exported function.** Threads run their work in `ThreadErrors::guard`
  (`solver/util.hpp`) and the starter rethrows after the join; exported functions catch everything and return an
  error code. An exception that escapes ends the host program.
- **Same input, seed, round budget and number of workers give the same layout,** bit for bit. Time budgets do not.
  The number of workers is part of it: by default it follows the number of cores (`resolve_n_workers`).
- **A speed change gives byte-identical layouts** (`np_prof --layout`, compare with `cmp`), and each shortcut has
  its plain version beside it in `bench/np_speed_equiv_test.cpp`.
- **Search numbers are `float`, the interface is `double`.** Jobs in small units are enlarged before the search.
- **The search works on simplified outlines and inner circles; what is returned is checked on the outlines
  themselves** (step 6). A part that fails the check is reported as not placed, never returned wrong.
- **Rotation limits hold exactly** in the search and in every pass (`post_pass_angles`).
- **Stop and time limits end every loop:** each pass asks `post_expired()` or its `Terminator`.
- Distances between parts are not the solver's business: every interface offsets the outlines before the call
  (`NpParams.spacing` is ignored).

- A sheet is the bounding box of its outline. Any other outline reaches the engine as keep-outs (the holes of the
  sheet); the interfaces build them. The exact-fit step for rectangles that fill a sheet is also theirs.

### Where to add things

| What | Where |
| --- | --- |
| A geometry shortcut | `geometry/`, with a counter (`NP_COUNT`) and a case in `np_speed_equiv_test.cpp` |
| A new move or sampling rule | `solver/sampler.hpp` or `optimizer.hpp`, behind a switch until measured (`tools/bench3dm/bench.py`, paired seeds) |
| A new way to use several sheets | its own driver header beside `bin_driver.hpp`, chosen in `Search::choose_driver` (`solver/job/search.hpp`) |
| A pass after the nest | its own file in `solver/passes/`; it must keep rotation limits, ask `post_expired()` and leave only checked poses |
| A tuning constant | `solver/constants.hpp` with one line saying why it has this value |
| A switch for an experiment | one `getenv` read at the start of the solve, one row in the table "Switches" below; remove it when the experiment is decided |
| A new exported function | append to `nest_physics_capi.h`, body in a try block, declaration in C# (`NestPhysicsWrapper.cs`), `tools/api_test` |

### How to test

```
python tools/run_tests.py                 # all engines; add --full --base <tag> before a release
cmake -S src/cpp/collision -B build/np -DNEST_PHYSICS_BUILD_TESTS=ON && cmake --build build/np
build/np/np_geom_test                     # geometry, loss, contact skin, threads (--old shows the old defects)
build/np/np_speed_equiv_test              # every speed shortcut against its plain version
python tools/bench3dm/np_versions.py ...  # quality and CPU time of several versions on one fixed public set
```

[collision.md](https://github.com/petrasvestartas/OpenNest/blob/research/research/speed/collision.md) says where the time goes, [EXPERIMENT_LOG_COLLISION.md](https://github.com/petrasvestartas/OpenNest/blob/research/research/EXPERIMENT_LOG_COLLISION.md) what was tried.

## Build
    g++ -std=c++20 -O3 -march=native -pthread -fopenmp-simd nest_physics.cpp -o nest_physics.exe

## Run
    nest_physics.exe <input.json> <output.svg> <budget>

budget: `120` = 120 seconds (anytime) | `3000i` = 3000 iterations (deterministic, reproducible)

## Overlap signal
Overlaps are resolved by minimising a per-pair overlap penalty. Since 2026-12 this is sparrow's loss: the square
root of a pole-pair overlap AREA proxy times a size penalty (Algorithms 3 and 4 of the sparrow paper,
`solver/overlap.hpp`). It replaced a penetration-DEPTH proxy of our own, which is still available
(`NP_PAIR_LOSS=depth`, and under `NP_LEGACY=1`). On sparrow's 15 benchmark instances x 5 seeds at equal round
budgets the area loss packs +1.41 percentage points denser (59 runs better, 1 equal, 15 worse) at 0.75 x the CPU
time per round; see [EXPERIMENT_LOG_COLLISION.md](https://github.com/petrasvestartas/OpenNest/blob/research/research/EXPERIMENT_LOG_COLLISION.md). The depth proxy added a squared length to
a length, so its behaviour depended on the document unit.

## Multi-sheet modes (`NpParams.fit_mode`)
- `0` all parts, fewest sheets (default): greedy sequential fill (`solver/driver.hpp` `greedy_fill`) -
  strip-pack the remaining parts, cut the first sheet-wide column off as a finished sheet, carry the
  overflow to the next sheet.
- `1` one sheet, max fill: overflow is reported unplaced.
- `2` all parts, GLOBAL bin pack (`solver/bin_driver.hpp` `bin_pack_columns`): k sheets are one strip of
  k sheet-wide columns separated by keep-out gaps (registered as strip holes), so the separator moves and
  swaps parts across sheets freely. LBF on the wide strip, then exploration shrinks only the LAST column
  and drops it (k -> k-1) as soon as a feasible layout leaves it empty; compression then squeezes the
  last column (usable remnant). Each column is finally translated to its own sheet, compacted and
  verified exactly like mode 0, so every post-pass runs unchanged. Needs uniform sheet sizes (per-sheet
  holes are fine) and a non-preview budget (`iter_budget >= 500` in iteration mode); otherwise it prints
  `[np] fit_mode 2 -> greedy fallback (...)` and runs mode 0. Everything scales from the sheet size and
  the part areas; there are no instance-specific constants.

- `3` all parts, GROUP & FILL (`solver/group_fill.hpp` `group_fill`, C++ port of the Python prototype
  `tools/bench3dm/groupfill_nfp.py`). Decides explicitly which large parts share a sheet, then packs
  every sheet as ONE joint pack with the one-sheet fit-1 machinery (`prio_fill_one`, E1 mandatory / placed-area path):
  1. classes: PLATES = area >= `NP_FM3_PLATE_FRAC` (0.05) of the largest usable sheet area (at most
     `NP_FM3_GROUP_MAX` = 24); LONG = not a plate, polygon diameter >= `NP_FM3_LONG_FRAC` (0.33) x the largest sheet
     dimension; SMALL = rest.
  2. sheet TYPES = distinct (size, keep-out set). Sheet holes and irregular outlines (which reach the engine as
     keep-outs, see component_nest.cs `NonRectFrameKeepouts`) are respected everywhere; usable area = bbox - keep-outs.
  3. per type, single-sheet feasibility tests of plate groups: singles, pairs, triples whose pairs fit, quads whose
     triples fit, largest area first, area <= 0.98 usable. LBF into the sheet (keep-outs on), LBF failures within
     1.25 W re-tested with `NP_FM3_TEST_ROUNDS` (150) exploration rounds; caps `NP_FM3_MAX_TESTS` (3000) /
     `NP_FM3_MAX_UPGRADES` (400) are COUNTS, so iteration-mode runs stay deterministic. Run on the portfolio threads.
  4. assignment = branch-and-bound exact cover (largest uncovered plate branched first) of the plates by feasible
     (type, group) pairs, sheet counts per type respected, at the smallest sheet count k whose usable area holds
     every part x (1 + `NP_FM3_SLACK`, 0.06); at that k as many of the largest plates as possible (uncovered plates
     become fillers), plus, for diversity, a full cover with at most one more sheet. Covers ranked by the free band
     right of each group's test layout; the best `NP_FM3_CHAINS` (n_threads - 1) go to the portfolio.
  5. per sheet, tightest first: joint pack of plates (mandatory) + the long parts assigned to it (worst-fit by free
     area, a long part one sheet drops is carried to the next) + small parts by area to `NP_FM3_TARGET` (0.90) of the
     usable area (`NP_FM3_KNAP_MAX` 24 at most); then the remaining parts are packed into the frozen layout; after all
     sheets the leftovers are offered to every sheet again (whole-sheet repack, current parts mandatory), then seated
     into holes of placed parts (part_holes_mode >= 1), then packed onto further unused sheets (fit 0 greedy; with
     mixed sizes the smallest sheet that holds them first); finally the least-filled sheet is re-packed for the
     smallest bounding rectangle of its used region (strip-height sweep done as a keep-out band, so it also works on
     irregular sheets; `NP_FM3_REMNANT=0` off). Same-type sheets are renumbered fullest first, remnant last.
  6. portfolio over covers / seeds on `NpParams.n_threads` threads (default 4; `NP_FM3_THREADS` overrides), every
     chain with one best-of-N worker; every candidate is vetted by the C ABI's exact final verification. Unless a
     chain already reached the area lower bound with nothing left over, the plain fit 2 run (fit 0 for mixed sheet
     sizes) then runs with all n_threads workers as a BASELINE member (`NP_FM3_BASELINE=0` off). Winner: fewest
     unplaced, fewest sheets, smallest used sheet area, least material on the least-filled sheet. stderr
     `[np] fit_mode 3: winner ...` names it (`NP_FM3_VERBOSE=1` prints per-chain / per-sheet lines).
  Budget: iteration mode gives EVERY joint pack the caller's `iter_budget` (`NP_FM3_PACK_FRAC` scales it), so fit 3
  costs several fit-1 calls per sheet; time mode treats `time_budget_secs` as the whole-run deadline. Drop-policy
  retries per pack `NP_FM3_PRIO_RETRIES` (2), single-part insertions per pack `NP_FM3_ALONE_CAP` (4). Anytime: cancel
  / the deadline stop every pack; the best verified layout so far is returned (parts not reached stay unplaced).
  Preview budgets (`iter_budget < 500`) fall back to fit 0.

## Switches (environment variables), all in one place

No interface sets any of them; they exist for measuring and for looking into a run. Each is read once at the start of
a solve. "Decided" switches are kept so that a result of an older version can be reproduced; "experiment" switches
are off and may go when their question is closed. Details of a switch are in the sections below. A new switch needs
a row here.

| Switch | Default | Read in | Kind |
| --- | --- | --- | --- |
| `NP_LEGACY=1` | off | capi | decided: all defaults of before 2026-10 at once |
| `NP_PAIR_LOSS=area\|depth` | area | capi | decided (2026-12), under review for long strips |
| `NP_GEOM_FIXES`, `NP_EXACT_FIT`, `NP_ROBUST_CONTAIN`, `NP_LOSS_GUARD`, `NP_SIMPL_SYM`, `NP_POST_FIXES`, `NP_TIME_BUDGET_TOTAL` | 1 | capi | decided: repairs of 2026-12, `=0` shows the old defect |
| `NP_LOSS_GUARD_CAP` | 1e10 | capi | decided |
| `NP_SMART_ROT`, `NP_SIMPL_BBOX` | 1 | capi | decided (2026-10) |
| `NP_SMART_ROT_P` | 0.5 | capi | tuning value of `NP_SMART_ROT` |
| `NP_SIMPL_MAXDEV` | 1e-4 x sheet diagonal | capi | decided; value in model units |
| `NP_EXPL_STRIKES`, `NP_EXPL_NOIMPR` | 2, 50 | capi | decided (2026-10); 0 = 3, 200 |
| `NP_COMPACT_HOLE_GUARD`, `NP_FILL_GAPS`, `NP_DROP_INVALID` | 1 | capi | decided; `=0` for comparisons only (`NP_DROP_INVALID=0` returns unchecked layouts) |
| `NP_COMPACT`, `NP_COMPACT_MULTIDIR`, `NP_POLES`, `NP_FIT_MODE` | from `NpParams` | capi | override of an interface value |
| `NP_WORKERS`, `NP_STARTS_WORKERS`, `NP_WARM_WORKERS` | 4; 24 for one sheet and Fit 2; 12 in the other modes | capi | attempts per round (one start, several starts, warm insertion); changes the layout |
| `NP_THREADS` | 75 % of the cores | `solver/optimizer.hpp` | threads that share the attempts; with an iteration budget the layout stays the same |
| `NP_NEAR_FIT` | 1 | capi | decided (2026-12): one sheet first, see below |
| `NP_PARALLEL_STARTS` | off | capi | experiment: several starts side by side |
| `NP_FM3_THREADS` | `NpParams.n_threads` | capi | override |
| `NP_ALL_PASSES` | 1 | capi | decided (2026-12): the passes go on when the parts fit the sheet, see below |
| `NP_STRIP_FULL_BUDGET` | off | capi | one sheet: spend the whole budget (strip benchmarks) |
| `NP_EXPL_STEP0`, `NP_EXPL_TARGET`, `NP_BISECT`, `NP_MIN_WIDTH_STOP`, `NP_CD_THRESHOLD`, `NP_SMART_ROT_BIG`, `NP_SMART_ROT_BIG_FRAC`, `NP_SMART_ROT_TILT`, `NP_HOLES_FIRST`, `NP_GAP_ROT`, `NP_GAP_GRID` | off or the built-in value | capi | experiment, off; notes on each below |
| `NP_PRIO_AREA`, `NP_PRIO_RETRY_BUDGET`, `NP_PRIO_MAX_RETRIES` | off, 1.0, 6 | capi | priority path of Fit 1 |
| `NP_MS_EXACT` | 1 | capi | `np_nest_multi` with a start layout keeps exact outlines |
| `NP_BIN_ROTATE_COL`, `NP_BIN_EVICT`, `NP_BIN_EVICT_EVERY`, `NP_BIN_COLWALLS`, `NP_BIN_SWEEP_AFTER`, `NP_BIN_BFD` | off | `solver/bin_driver.hpp` | experiment (Fit 2), off; notes on each below |
| `NP_BIN_QT_DEPTH`, `NP_BIN_STRIKES`, `NP_BIN_NOIMPR`, `NP_BIN_GAP_FRAC`, `NP_BIN_STEP_CAP` | engine depth, 3, 200, 0.10, 0.02 | `solver/bin_driver.hpp` | tuning values of Fit 2 |
| `NP_FM3_PLATE_FRAC`, `NP_FM3_GROUP_MAX`, `NP_FM3_GROUP_SIZE`, `NP_FM3_LONG_FRAC`, `NP_FM3_TEST_ROUNDS`, `NP_FM3_MAX_TESTS`, `NP_FM3_MAX_UPGRADES`, `NP_FM3_SLACK`, `NP_FM3_CHAINS`, `NP_FM3_TARGET`, `NP_FM3_KNAP_MAX`, `NP_FM3_PACK_FRAC`, `NP_FM3_CHAIN_FRAC`, `NP_FM3_PRIO_RETRIES`, `NP_FM3_ALONE_CAP`, `NP_FM3_REMNANT`, `NP_FM3_BASELINE` | 0.05, 24, 4, 0.33, 150, 3000, 400, 0.06, threads - 1, 0.90, 24, 1.0, 0.5, 2, 4, 1, 1 | `solver/group_fill.hpp` | tuning values of Fit 3 (see "Multi-sheet modes") |
| `NP_MS_STRIKES`, `NP_MS_NOIMPR`, `NP_MS_FOCUS`, `NP_MS_OWN`, `NP_MS_OTHER`, `NP_MS_STRONG`, `NP_MS_POOL`, `NP_MS_SLICE`, `NP_MS_THREADS`, `NP_MS_MOVES`, `NP_MS_STRATEGY`, `NP_MS_BISECT`, `NP_MS_TRIES`, `NP_MS_SCHED`, `NP_MS_KICK_EVERY`, `NP_MS_KICK_SWAPS`, `NP_MS_STEP`, `NP_MS_STEP_CAP`, `NP_MS_WIDEN`, `NP_MS_WIDEN_MAX`, `NP_MS_BIG`, `NP_MS_AREAW`, `NP_MS_INSET`, `NP_MS_LOAD`, `NP_MS_REPACK`, `NP_MS_CUT0`, `NP_MS_CUT_MIN`, `NP_MS_KICK` | see `ms_params_from_env` | `solver/multi_sheet.hpp` | tuning values of the experimental `np_nest_multi` |
| `NP_BIN_VERBOSE`, `NP_FM3_VERBOSE`, `NP_MS_VERBOSE`, `NP_MS_DEBUG_SUBSET`, `NP_EXPL_VERBOSE`, `NP_LOSS_TRACE`, `NP_SIMPL_REPORT` | off | their drivers, capi | print only, same layout |
| `NP_TEST_POKE`, `NP_TEST_SHIFT` | not in a release build | capi | defect injection of `np_bench` (`NP_TEST_SEAMS`) |

Removed 2026-12-23: `NP_BIN_GROUPFILL` with `NP_BIG_PIN` and `NP_GROUP_*` (a group start inside Fit 2). Fit 3
(`solver/group_fill.hpp`) does that job; the switch was off and nothing set it.

## Defaults (2026-10) and `NP_LEGACY`
Measured neutral-or-better on the np_bench gates (see "Tests" below) and therefore ON by default:
`NP_SMART_ROT=1` (smart orientation candidates), `NP_SIMPL_BBOX=1`, `NP_SIMPL_MAXDEV` = 1e-4 x the diagonal of sheet
0's bounding box (0.63 mm on 6000 x 2000, 0.14 on 1000 x 1000; relative, so the same in mm and m documents), and the
cheaper exploration stall `NP_EXPL_STRIKES=2 NP_EXPL_NOIMPR=50`. `NP_SMART_ROT_BIG` stays OFF (harmful). Each env var
still switches its lever off (`=0`) or sets a value; `NP_LEGACY=1` restores every old default at once and is
byte-identical to the pre-change engine on every np_bench `--dump` gate.

Added 2026-12 (upstream sync, section below), all ON by default and all OFF under `NP_LEGACY=1`: `NP_PAIR_LOSS=area`,
`NP_GEOM_FIXES=1`, `NP_EXACT_FIT=1`, `NP_ROBUST_CONTAIN=1`, `NP_LOSS_GUARD=1`, `NP_SIMPL_SYM=1`, `NP_POST_FIXES=1`,
`NP_TIME_BUDGET_TOTAL=1`, `NP_ALL_PASSES=1`. The first and the last change the packing (measured), the others are bug fixes. With all of them
switched off the library is byte-identical to the 2026-10 defaults on the np_bench `--dump` gates.

- `NP_SIMPL_SYM=0` measure the outline cap (`NP_SIMPL_MAXDEV`) from the collision outline to the drawn one only.
  Default: both directions, so no notch or other feature deeper than the cap is closed, however narrow.
  `NP_SIMPL_REPORT=1` prints per part the deviation, the deepest lost feature and the cap.
- `NP_POST_FIXES=0` old behaviour of the passes after the nest: hole and gap filling try 16 / 24 equal angles for
  every part (turning parts whose rotation is fixed or limited), a pair counts as overlapping when the parts only
  touch and one of them cannot be shrunk, and a part left without a sheet is not tried again.
- `NP_TIME_BUDGET_TOTAL=0` (time budgets, sheet-by-sheet mode) give sheet 0 65 % and every further sheet 25 % of
  the budget again. Default: the time that is left is divided over the sheets still expected, so the search of
  all sheets together stays within the budget. Iteration budgets are not affected.
- `NP_NEAR_FIT=0` switches off "one sheet first" (sheet-by-sheet mode). When the area of the parts still to place is at
  most 98 % of the free sheet, the strip shrinks in 2 % steps until it is as long as the sheet, and a layout at most
  12 % longer than the sheet is improved further until everything fits, with at most the 35 % of the budget that the
  first sheet leaves. If it does not fit in the end, the first layout is used.
- `NP_EXPL_STEP0=<fraction>` (default off) coarse-to-fine strip shrink: start with this step (0.02 = 2 %), halve it
  on every failed separation until it is back at 0.1 %. About +1.4 points of strip density at equal CPU when a
  pass has fewer than about a thousand rounds, level with the default on longer runs, about 35 % more CPU per
  round ([EXPERIMENT_LOG_COLLISION.md](https://github.com/petrasvestartas/OpenNest/blob/research/research/EXPERIMENT_LOG_COLLISION.md) E12).
- `NP_ALL_PASSES=0` (sheet-by-sheet mode) the first pass whose layout fits the sheet is the last, so parts that all lie on one
  sheet got 0.65 / 3 = 22 % of the budget. Default: the passes go on, for a larger rest. 33 jobs, 3 seeds, 4000 rounds: +2.6 points
  of filled material on the 19 jobs of one sheet, +0.3 on the others, none worse, 13 % more time in all. A job of one sheet takes about
  three times as long, in the median 8 s instead of 3.
- `NP_STRIP_FULL_BUDGET=1` (default off) a one-sheet run spends its whole budget instead of 65 % of it.

## Part priorities (E1, `np_nest_prio`, fit_mode 1 only)
`np_nest_prio(...)` = `np_nest` with one extra input right after `part_rotations`: `const int* part_priority`,
one int per input part (0 = normal, >0 = MANDATORY; NULL = exactly `np_nest`, which now forwards to it with
NULL). Fit modes 0 / 2 ignore it. With an array, fit_mode 1 (`solver/driver.hpp` `prio_fill_one`) changes its
objective from placed COUNT to: every mandatory part on the sheet first (a layout missing one ranks below any
layout that has them all), then the most placed AREA, then the narrowest width. Applied (a) across the
multi-starts, (b) when run_strip picks the layout to cut (`CutRankListener` ranks every feasible layout the
exploration / compression reports, so a wider layout that keeps the mandatory parts beats the narrowest one),
and (c) by a DROP POLICY. Attempt 0 is exactly the plain fit-1 run (same budget, passes, seed, LBF): a run
that drops nothing returns the plain layout. If attempt 0 does not keep every offered part, the normal parts
(area ascending) are dropped by bisection on how many of the smallest go: first the smaller half; a retry that
keeps all it was offered re-adds half of the dropped, otherwise half of the rest is dropped. Every retry runs
a COLD pack of the reduced set (fresh LBF, plain seed, `NP_PRIO_RETRY_BUDGET` x the plain budget, default 1.0
= exactly the plain call on that set) and, if that does not keep everything, a WARM start from the best
earlier layout whose set contains the reduced one, minus the dropped parts (no run at all if those already lie
inside the sheet); the better counts. At most `NP_PRIO_MAX_RETRIES` (default 6) retries per start; a drop count
whose whole offered area cannot beat the best layout already holding every mandatory part is skipped. Last,
an INSERTION run: the best layout holding every mandatory part is frozen as sheet keep-outs and the normal
parts it lacks are strip-packed into the free space; those inside the sheet are added (the joint pack can fail
with parts that fit once the big parts stay put). A
mandatory part is never dropped; if they cannot all fit, the best effort is returned and
`np_last_prio(&mandatory, &missing, &placed_area, &offered_area, &retries)` reports it (stderr:
`[np] prio attempt 0 / retry`, `[np] multistart ... mandatory missing`, `[np] prio verdict ... retries, strip
runs`). GLS / compression / LBF are unchanged; wall time grows with the retries (up to 2 strip runs each).
Mirrors: `NestPhysicsWrapper.np_nest_prio` / `np_last_prio`, `tools/bench3dm/engines.py`
(`flatten_np(instance, cfg, mandatory=...)` or a per-part `"priority"` key -> `inputs.prio` -> `solve_np`
calls `np_nest_prio`).

## Upstream sync (sparrow 07f8bf5 / jagua-rs 2.0.0, compared Dec 2026)
Full side-by-side table with file references: [ALGORITHM_COMPARISON.md](https://github.com/petrasvestartas/OpenNest/blob/research/research/ALGORITHM_COMPARISON.md); measurements and failed experiments:
[EXPERIMENT_LOG_COLLISION.md](https://github.com/petrasvestartas/OpenNest/blob/research/research/EXPERIMENT_LOG_COLLISION.md). Regression tests: `np_geom_test`
(`bench/np_geom_test.cpp`, built with `-DNEST_PHYSICS_BUILD_BENCH=ON`; exit code 0 = passed; `--old` runs the
pre-2026-12 behaviour and shows the defects as failing checks). A/B bench on sparrow's instance files:
`tools/bench3dm/bench.py`.

| upstream item | status | here |
|---|---|---|
| sparrow #190: GLS weights capped at 1e10 | PORTED, default on | `NP_LOSS_GUARD` (`=0` off), cap `NP_LOSS_GUARD_CAP` now 1e10 (was an opt-in at 1e20). Without the cap a weight reaches +inf and "best of N workers" always picks worker 0 |
| sparrow pair loss (paper Algorithms 3 / 4) | RESTORED as default | `NP_PAIR_LOSS=area` (default) / `depth`, `solver/overlap.hpp` `pairwise_overlap_loss` |
| sparrow #159: a sample range with equal ends is one candidate | PORTED, default on | `NP_EXACT_FIT`, `solver/sampler.hpp` `container_range`, `fits_strip_height`; a part exactly as tall as the sheet is placed instead of dropped |
| sparrow `lbf.rs`: start placement gives up at 2 x the summed diameters | PORTED (always on) | `solver/optimizer.hpp` `InitialPlacer::place_item`, counted from the end of the last keep-out; replaces an unbounded recursion |
| jagua-rs #138: centroid relative to vertex 0, strict hull sort, narrow-concavity area with the closing vertex, deeper pole search, optional extra poles | PORTED, default on | `NP_GEOM_FIXES`, `geometry/polygon.hpp`, `convex_hull.hpp`, `shape_ops.hpp` |
| jagua-rs #137: minimum edge length | PORTED, default on | `NP_GEOM_FIXES`, `geometry/shape_ops.hpp` `remove_short_edges`; ratio 1e-6 x diameter (upstream 1e-5) |
| jagua-rs #125 / #128 / #129: quadtree replaced by a sorted bbox index, edge boxes, y-monotone chains | NOT PORTED | exact either way (speed only); the quadtree engine stays |
| jagua-rs #121 / #130: offsetting fixes | NOT APPLICABLE | the host offsets, `offset_shape` is a stub here |
| sparrow #193: reflected poses | NOT PORTED | needs "may be mirrored" in and a mirror flag out of the C ABI; no host asks for it |
| own defect: containment probe of `brute_overlap` | FIXED, default on | `NP_ROBUST_CONTAIN`, `solver/driver.hpp`; the final compaction could move a part completely into another one |

### Earlier comparison (sparrow 0.3.0 / jagua-rs 1.1.0, Oct 2026)
This engine is a C++ port of sparrow (strip-packing optimiser) on jagua-rs (collision engine). Items from
sparrow 0.2.0-0.3.0 and jagua-rs 1.1.0 checked against the port; every ported item is behind an env switch
whose default reproduces the pre-sync engine byte for byte (np_bench `--dump` gates).

| upstream item | status | here |
|---|---|---|
| sparrow #156: jagua-rs `cd_threshold` 16 -> 64 | PORTED, switch | `NP_CD_THRESHOLD=<n>` (capi `engine.cd_threshold`, default 16) |
| sparrow #156: early-exit sample evaluation | ALREADY PRESENT | `solver/evaluator.hpp` `SpecializedHazardCollector::early_terminate` |
| sparrow #162 / issue #160: conservative minimum strip width stop | PORTED, switch | `NP_MIN_WIDTH_STOP=1` (upstream bound) / `=2` (+ continuous-rotation parts), `solver/optimizer.hpp` `strip_min_width_bound`, exploration + compression |
| sparrow #161: loss overflow to +inf must not turn into NaN | PORTED | zero-loss x inf-weight guard always on (bit-identical on finite weights): `OverlapEntry::weighted_loss`, `calc_weighted_loss`; weight cap `NP_LOSS_GUARD` (default on since 2026-12, `NP_LOSS_GUARD_CAP` 1e10); diagnostics `NP_LOSS_TRACE=1` |
| jagua-rs 1.1.0: simplified shapes stay within the original bbox | PORTED, switch | `NP_SIMPL_BBOX=1`, `geometry/shape_ops.hpp` `simplify_shape` (rejects ConvexConvex steps whose new vertex leaves the input bbox); report `NP_SIMPL_REPORT=1` |
| jagua-rs: generic hazard entities | NOT APPLICABLE | the port keeps a fixed `ObstacleRef` kind set (part / exterior / hole / quality zone); nothing here needs user-defined hazards |
| sparrow: orientation input format (explicit allowed-angle lists) | DEFERRED | the C ABI exposes `part_rotations` (N equal steps or free); arbitrary angle lists would need an ABI extension, no host asks for it yet |
| jagua-rs: `Arc<Item>` sharing | NOT APPLICABLE | `Part` already shares its shapes / caches through `std::shared_ptr`, copies are cheap |

Dev env knobs (read per solve):
- `NP_CD_THRESHOLD=<n>` (1..255, default 16) quadtree nodes with at most n active edges are collision-
  checked directly. Exact either way; only the traversal changes (speed, and FP summation order of losses).
- `NP_MIN_WIDTH_STOP=1|2` stop exploration / compression before a width below a provable lower bound:
  1 = max(total collision area / strip height, widest narrowest-fitting orientation of discrete-rotation
  parts); 2 = also continuous-rotation parts (3600 sampled angles, Lipschitz slack). Relative 1e-4 slack.
- `NP_LOSS_GUARD=0` do not cap GLS weights (default: capped at `NP_LOSS_GUARD_CAP`, 1e10); `NP_LOSS_TRACE=1` prints how
  many weight updates ended at +inf and how many of those had zero loss (NaN without the always-on guard).
- `NP_PAIR_LOSS=area|depth` pair loss (default `area`, see "Overlap signal").
- `NP_GEOM_FIXES=0` / `NP_EXACT_FIT=0` / `NP_ROBUST_CONTAIN=0` switch the 2026-12 fixes off one by one (table above).
- `NP_SIMPL_BBOX=1` collision-outline simplification never leaves the exact outline's bbox;
  `NP_SIMPL_REPORT=1` prints per part vertex counts, max outline deviation, bbox excursion, area change.
- `NP_PRIO_AREA=1` forces the fit-1 priority path (area objective, no mandatory parts) on plain `np_nest`.
  Default off: without it and without a priority array every mode is byte-identical to before E1.
- `NP_PRIO_RETRY_BUDGET=<f>` (priority path) budget of each retry strip run as a fraction of the plain fit-1
  run's budget (default 1.0). `NP_PRIO_MAX_RETRIES=<n>` retries per start (default 6, 0 = attempt 0 only).
- `NP_FIT_MODE=<n>` overrides `NpParams.fit_mode`.
- `NP_BIN_GAP_FRAC=<f>` keep-out gap between columns as a fraction of the sheet width (default 0.10).
- `NP_BIN_QT_DEPTH=<d>` quadtree depth of the wide strip (default: the engine depth, 4 - deeper trees measured slower, with bit-identical layouts).
- `NP_BIN_STEP_CAP=<f>` largest last-column shrink step, as a fraction of the sheet width, the adaptive
  (bisecting) step may grow to (default 0.02; the base step is the separator's 0.001).
- `NP_BIN_VERBOSE=1` progress lines on stderr: one `[bin] SNAP` line per dropped column (round, new k,
  rounds since the previous drop, part count / area of the new last column) and a `[bin] done` summary
  (k0, snaps, rounds per snap, failed relaxations, column rotations, evictions tried/ok, lever flags).
  They are plain C stderr writes, so they also appear when the DLL is loaded from Python via ctypes
  (fd 2 of the host process; a Python-level `sys.stderr` replacement does not capture them).
- `NP_BIN_ROTATE_COL=1` before exploring and after every column drop, swap the least-filled column with
  the last one (rigid +-delta*P moves), so the shrink attacks the emptiest column. Only when all
  per-sheet keep-outs are identical. Default OFF: on the synthetic sets it never saved a sheet and cost
  one (30 C-parts, seed 100: 3 -> 4 sheets).
- `NP_BIN_EVICT=1` targeted eviction: every `NP_BIN_EVICT_EVERY` (default 4) failed relaxations since the
  last column drop, and when the last column sits at its width floor with <= 3 parts, move every
  last-column part to its best weighted-overlap pose inside the other columns, then relax. Default OFF:
  a failed relaxation costs ~1000 rounds, so a 4000-round run sees ~3 failures and the eviction rarely
  fires (0 successes measured).
- `NP_BIN_COLWALLS=1|2` per-column walls: every non-last column gets its own right wall (its keep-out
  band starts at c*P + w_c - guard). When the last-column squeeze stalls (`NP_BIN_SWEEP_AFTER`, default
  1 failed relaxation, or the last column at its floor) a COMPACTION SWEEP shrinks the walls of columns
  0..k-2, densest first, by an adaptive step (short separator budget per attempt; a failing attempt is
  reverted, tracker rebuilt from scratch). Mode 1 then releases the walls so the squeezed-out right-end
  bands become free space (eviction, if on, samples them first); mode 2 keeps the walls. Compression
  starts with one sweep over all columns (walls kept). Off by default: on the synthetic sets it cuts the
  total used width (30 C-parts: -6 %) but moves sheet counts both ways (+1 / -1 over 9 runs); on
  a large job (20000 rounds) it left the 6th sheet at 72 % of W instead of stalling at 94 %.
- `NP_BIN_BFD=1` balanced start: instead of the left-to-right LBF, best-fit-decreasing over k_lb+1
  pre-created columns. Parts in LBF order (convex-hull area x diameter, descending); each tries the
  columns with the most free area first and is placed by the LBF evaluator sampled inside that column
  (collision-free only); a part no column accepts opens a new column. Verbose prints the start's
  per-column fill.
- `NP_BIN_STRIKES=<n>` / `NP_BIN_NOIMPR=<n>` (fit 2 exploration only; defaults 3 / 200 = the separator's
  own): a failed relaxation costs about strikes x no-improvement rounds before the explorer diversifies.
- `NP_SMART_ROT_BIG=1` (needs `NP_SMART_ROT=1`): parts whose convex hull is >= `NP_SMART_ROT_BIG_FRAC`
  (default 0.08) of sheet 0's area sample rotations ONLY from their smart set, coordinate descent clamps
  the rotation to +- `NP_SMART_ROT_TILT` degrees (default 3) around the nearest smart angle, and the
  perturbation swap snaps them to the nearest smart angle. Small parts keep the mixed sampling.
- `NP_SMART_ROT=1` (all modes) continuous-rotation parts also sample a smart orientation set: the
  min-area bounding rectangle angle (rotating calipers on the hull) and the longest-edge angle, each +
  quarter turns (<= 8 angles, bboxes cached at build_part); drawn with probability `NP_SMART_ROT_P`
  (default 0.5), else the uniform grid. Used by LBF and the separator alike; coordinate descent still
  refines. Off => byte-identical.- `NP_SIMPL_MAXDEV=<d>` (all modes; model units, e.g. `0.5` for mm) caps how far the collision outline may
  stand proud of the exact outline. The simplify tolerance is an AREA ratio (1e-3), so its absolute error
  grows with part size (a 4.7 m^2 plate sat up to 9 mm outside its true outline); with the cap each part's
  tolerance is tightened 10x at a time until the outline is within `d` (exact outline below 1e-7). Big parts
  get more vertices (slower per eval); small parts are untouched. Off => byte-identical.
- `NP_EXPL_TARGET=1` (strip path, fit 0/1) exploration never shrinks past the sheet width: a 0.1% step that
  would overshoot it is clamped to exactly the sheet width, so the last step fights the real wall, not one
  up to 6 mm tighter. Off => byte-identical.
- `NP_EXPL_STRIKES=<n>` / `NP_EXPL_NOIMPR=<n>` (strip path, fit 0/1; defaults 3 / 200) the strip-exploration
  separator's strike limit / rounds without improvement - the fit 0/1 twin of `NP_BIN_STRIKES` /
  `NP_BIN_NOIMPR`. A failed width whose residual is a hairline touch sits on the overlap proxy's epsilon floor
  and never "improves", so it burns all 3 x 200 rounds; 2 / 50 makes failures ~6x cheaper and buys more
  perturbation (basin) hops per budget. Off => byte-identical.
- `NP_EXPL_VERBOSE=1` diagnostic trace on stderr: every relax outcome (width, round, loss, per-part rotation +
  bbox, non-zero pair/container losses with GLS weights), strike ends, perturbation swaps, compression
  attempts and run_strip passes. Print-only => byte-identical.

### Optional worker limits and warm repair research API

Every relaxation round makes a number of independent attempts and keeps the best. With an iteration budget there are 4 in the normal mode (Fit 0) and 12 in the others, whatever the number of cores, so that a seed gives the same layout with any of them, and 24 from the second pass on where all parts could be on one sheet, and in Fit 2 (131 sheets, 133 with 12); with a time budget one per thread. Earlier measurement, 13 public jobs of 3 to 5 sheets, 5 seeds each: 248, 250 and 251 sheets with 8, 12 and 24 attempts, CPU time 759, 1039 and 1922 s, time calculated for a computer with 8 threads 190, 173 and 320 s. The attempts are shared by 75 % of the cores, or by `NP_THREADS` threads. `NP_WORKERS=4` sets the attempts for ordinary **single-start** cold C API calls, which changes the layout. Accepted values are integers from 1 through 256; invalid values are ignored. Multi-start portfolios continue to use `NP_STARTS_WORKERS`; `NP_WORKERS` does not override that path. Explicit warm calls use `NP_WARM_WORKERS` instead (a positive integer; unset uses the existing worker selection).

`np_nest_warm_one` is an opt-in research API, not the default Grasshopper solve path. It accepts the existing `np_nest` arguments plus four arrays immediately after `part_rotations`: `warm_present`, `warm_tx`, `warm_ty`, `warm_angle`. Arrays contain one entry per input part, with transforms in the same source coordinates and radians as ordinary C API output. Supply one sheet; every input part is required. The Python research adapter is `tools/bench3dm/engines.py::solve_np_warm`.

The solver retains supplied transforms initially, appends every missing part outside the target sheet at a legal height-fitting orientation, and compresses the complete strip while allowing all neighbors to move. If conservative collision outlines or float conversion make the supplied seed overlap, up to 10% of the budget sanitizes the complete expanded seed. Optimization starts only after zero proxy loss. Appended continuous rotations use a finite orientation sample.

Return 0 means every requested part was returned on sheet 0 and native output quality checks passed. Return 1 means no complete repair; return 2 means invalid or unsupported input. On failure, supplied incumbent transforms are restored exactly and absent parts remain unplaced; overlap/out-of-bounds quality fields are -1 (unknown), not a clean-layout certificate. A complete validated best snapshot may be returned even when cancellation was requested. Independently validate the returned polygons before accepting a research candidate.

This path supports fit modes 0/1 and rejects reduced or unsupported inputs. Part-hole nesting is not preserved as a parent/child constraint: the repair collision stage treats outer outlines as solids, so it may move children out of holes or fail. It never drops required parts to claim success. No five-sheet result or optimality guarantee follows from enabling this API.

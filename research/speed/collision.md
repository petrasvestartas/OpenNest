# Where the time goes in the collision solver (`src/nest_physics_cpp`)

Measured on 2026-12-22 on a shared, busy machine (load 25 to 40), at most two threads. `perf` is not available
there, so the numbers come from tools that are now in the repository:

- `bench/np_prof.cpp`: runs one job through `np_nest` with fixed work (`--iters`), prints CPU time, wall time, rounds
  and memory, writes the layout as bit patterns (`--layout`, compare with `cmp`), samples stacks on a timer (`--prof`)
  and can press "stop" after some seconds (`--cancel-at`).
- `tools/bench3dm/np_prof_report.py`: turns the samples into tables (`--phases` gives the table below).
- `geometry/counters.hpp`: operation counters, compiled in only with `-DNP_COUNTERS`.
- `tools/bench3dm/np_prof_instance.py`: writes the job files (sparrow's instances or synthetic ones).

Timing noise on this machine is about ±30 % per run. Statements about speed therefore rest on operation counts and
on five interleaved repetitions (median); statements about "same result" rest on byte-identical layout files.

## Phases, one worker, fixed work

Share of CPU time before the work (first number) and after it (second number). swim: 48 parts of 30 to 90 points.
gear: 60 parts of 120 points. shirts x3: 297 parts of 8 kinds.

| Phase | swim | gear | shirts x3 | Grows with | Data structure | Verdict |
| --- | ---: | ---: | ---: | --- | --- | --- |
| Overlap measure (sums over pairs of inner circles) | 31 / 31 % | 13 / 12 % | 25 / 26 % | evaluations x neighbours x circles² (up to 48 x 48) | two flat arrays of circles | improved (stops early); next: 4 or 8 at a time |
| Quadtree queries with outline edges | 19 / 25 % | 36 / 44 % | 8 / 13 % | evaluations x points per outline x 4.5 nodes | quadtree, depth 4, edges cut per cell | improved; still the main cost for outlines of many points |
| Quadtree queries with inner circles | 12 / 15 % | 7 / 6 % | 12 / 13 % | evaluations x circles | the same | fine |
| Is one part inside another | 2 / 2 % | 1 / 1 % | 3 / 6 % | evaluations x neighbours | point in polygon | improved |
| Notes per tried position (which neighbours were hit) | 5 / 5 % | 8 / 7 % | 4 / 4 % | evaluations | was a map, now a list with stamps | improved |
| Sampling and descent, rest | 4 / 4 % | 10 / 9 % | 3 / 3 % | evaluations | | fine |
| Quadtree updates (a part moves) | 9 / 4 % | 5 / 2 % | 11 / 6 % | moves x cells x edges | vectors per cell | improved |
| Pair-loss table (updates, weights, copies) | 1 / 1 % | 0 / 0 % | 7 / 14 % | rounds x parts² | triangular matrix | improved a little; sparse update possible |
| Saving and restoring layouts | 0 / 0 % | 0 / 0 % | 1 / 0 % | restores x parts | slot map | improved (was parts² per restore) |
| Strip width changes | 4 / 5 % | 2 / 2 % | 3 / 4 % | changes x parts | | fine |
| Preparing parts (inner circles, simplification) | 10 / 3 % | 15 / 13 % | 16 / 1 % | kinds x points² | | improved (once per kind, was once per copy) |
| Passes after the nest (compaction, gap filling, checks) | 1 / 1 % | 2 / 2 % | 3 / 4 % | parts² per sheet; with many sheets see below | all pairs | fine for one sheet, costly for many sheets |

The total fell, so an unchanged phase shows a larger share. Costs per operation after the work (swim): one overlap
measure of two parts 0.8 microseconds (about 13 rows of circles), one quadtree node visit 40 ns, 183 tried positions
per move, 85 % of the tried positions are given up early.

## What was changed

All of these give byte-identical layouts for a fixed iteration budget (25 runs: 14 jobs with one worker, 3 with three
workers, modes 0, 2 and 3 with sheets and with holes, mode 1 with holes, preview budget).

| Change | Effect in operation counts |
| --- | --- |
| Parts with the same outline are prepared once | 297 preparations become 8 (shirts x3), 99 become 8 (shirts) |
| The progress report reads the saved layout instead of rebuilding it | one rebuild of the whole layout per report gone (8 % on 297 parts) |
| The sum over circle pairs stops when the position is already worse than the best one | 30 to 50 % fewer rows |
| Notes per tried position: list with stamps instead of a map; edge order computed once per part | no allocation per tried position |
| A cell's list of obstacles is moved, not copied, when the cell splits | fewer copies |
| Restoring a layout finds each part by its key | 70 to 85 % fewer quadtree insertions, restores from 250 to 10 |
| Edge against the four quarters of a cell: one comparison per quarter where that is exact | |
| Point in polygon skips edges that are clearly above or below; one square root per search step | |
| Parts with a loss are found in one pass over the pair table | 14 % phase on 297 parts, partly removed |
| Gap filling on earlier sheets skips a search that already failed for a copy of the same part on that sheet | 1000 parts in 200 kinds, one round: 17 s to about 10 s |

CPU seconds, five interleaved repetitions, median, 3000 nominal rounds, one worker (start of the work against the
state before the last two rows):

| Job | Before | After | Ratio |
| --- | ---: | ---: | ---: |
| albano (24 parts) | 1.05 | 0.61 | 0.58 |
| trousers (64) | 0.94 | 0.56 | 0.60 |
| shirts (99) | 1.66 | 0.64 | 0.39 |
| swim (48) | 1.63 | 0.94 | 0.57 |
| swim, free rotation | 3.37 | 1.86 | 0.55 |
| gardeyn2 | 1.72 | 1.38 | 0.80 |
| 120 rectangles | 1.67 | 0.98 | 0.58 |
| 60 gears of 120 points | 5.16 | 5.02 | 0.97 |
| 120 mixed parts | 2.04 | 1.59 | 0.78 |
| shirts x3 (297) | 3.85 | 2.25 | 0.59 |
| 240 mixed parts | 6.44 | 5.22 | 0.81 |
| Sum | 29.5 | 21.0 | 0.71 |

The spread within a row is large (minimum to maximum up to a factor 2 on this machine); an earlier series of the same
kind gave 0.76 for the sum. Read it as "a quarter to a third less CPU time, more for jobs with many copies, almost
nothing for outlines with very many points".

## Time limits

| Case | Before | After |
| --- | --- | --- |
| Mode 3, 10 s time budget, 60 parts, 6 sheets, 2 workers, through `np_nest` | 21.7 s | 9.3 s |
| The same job through `opennest_job`, mode 2 | 18.7 s | 10.8 s |
| The same job through `opennest_job`, mode 3 | 32.2 s | 11.2 s |
| 1000 parts in 200 kinds, 500 rounds, wall limit 20 s, `opennest_job` | 39.8 s, 35 parts lost | 22.2 s, all placed, 10 sheets |
| The same, wall limit 60 s | 75 s, 24 parts lost (measured by the owner of the runner on a similar job) | done in 34.9 s before the limit, all placed, 9 sheets |
| The same, one round, no limit | 34.2 s | 20.4 s, same layout |

Causes found:

- Mode 3 gave the whole time to its chains and then the whole time again to the plain run it compares with. A pack
  that had started before the deadline ran all its retries. Now the chains get half (`NP_FM3_CHAIN_FRAC`), the plain
  run the rest, and one shared limit (`g_time_limit_at` in `solver/util.hpp`) ends every strip run of a phase.
- `opennest_job` runs modes 2 and 3 as a second stage after a sheet-by-sheet stage and gave each stage the whole time.
  Now stage 1 gets 40 % and stage 2 what is left.
- After a stop (wall limit, stop button) the gap filling went on for 10 to 20 s, because it only looked at the time
  budget, never at the stop. It now ends at once; what it had moved is valid.
- A stopped sheet-by-sheet run cut its unfinished strip into sheets at fixed positions, through the parts lying
  across a cut; those were then removed as invalid. It now starts each sheet at the left edge of the first part that
  is still waiting and takes only parts that fit completely. No part is lost; the stopped layout uses a sheet more
  than a finished one (10 instead of 9).

Iteration budgets are not touched by any of this (same 25 byte-identical runs).

Still true and documented by the earlier work: with one sheet a time budget is used only to 22 % (0.65 / 3 of it),
unless `NP_STRIP_FULL_BUDGET=1`. A "20 s" run of swim returns after 4.5 s.

## Waiting, repeated work, unused results

- Workers wait on a condition variable, not in a loop. CPU time grows in step with the number of workers: at the same
  number of rounds, 1, 2 and 4 workers did 327 000, 509 000 and 1 018 000 evaluations (swim). Per CPU second the rate
  stays the same (about 300 000), so there is no loss in the engine itself. Every worker but the best one is thrown
  away each round, by design. The default is 75 % of the cores, 18 workers on 24 cores. Whether 18 times the CPU time
  gives better layouts than 4 times was not measured here; it is a quality question (see proposals).
- Sheet by sheet with many sheets repeats work: for every sheet the whole rest of the job is laid out as one strip and
  compacted, and only the first sheet width of it is kept. On 1000 parts and 9 sheets a single round costs 10 s after
  the change above: a quarter in the first layout of each strip, a quarter in the compaction of each strip, the rest
  in gap filling. This is the largest remaining cost for big jobs.
- Mode 2 does about four times the evaluations of mode 0 per round (8.8 against 2.8 moves per round). The rounds are
  heavier, not wasteful.
- Start-up: preparation of parts is now per kind; the job runner adds 4 to 20 ms up to 100 kinds (measured by the owner of the runner).

## Compared with sparrow (the published original, one worker, 20 s)

| Job | sparrow evaluations per second | ours | sparrow moves per second | ours |
| --- | ---: | ---: | ---: | ---: |
| swim | 266 000 | 226 000 | 1460 | 1240 |
| shirts | 410 000 | 258 000 | 2200 | 1390 |

Both use about 180 evaluations per move, so the search itself does the same thing. sparrow's numbers count only its
separation phases; ours are the whole run including preparation and the passes after the nest, so the true distance
is smaller than the table shows. sparrow was built here without its optional SIMD feature, so that is not the
reason. What remains was not traced; candidates are its newer quadtree setting (64 edges per cell, here 16, switch
`NP_CD_THRESHOLD`) and the cost of our extra passes.

## Tried without gain

- A deeper quadtree (depth 5, 6, 7): up to five times fewer edge tests, but more node visits and more cutting of
  edges; no less CPU time. Layouts stay the same.
- A grid of bounding boxes for the gap filling: no gain, the exact overlap test behind it dominates. Removed again.

## Versions compared, 2026-12-23

`tools/bench3dm/np_versions.py`: June 2026 (bc2ea14), v2.97, v2.100, v2.104, v2.107 and the state of the day, each
built from `git archive`. 43 public or generated jobs, same seed, 4000 rounds asked for, 2 workers in every build
(old builds take the workers from the cores, so `hardware_concurrency` is made to answer 2), CPU time, layouts
checked with shapely on the original outlines.

- No job where the state of the day is worse than an older version by more than the spread between seeds. v2.97,
  v2.100 and v2.104 give the same numbers; v2.107 changed jobs on sheets under 100 units (they are solved enlarged:
  metres now equal millimetres; jakobs1 11.96 to 12.05 on 11 seeds, standard deviation 0.10).
- Against June, same work: 0.4 to 0.5 of the CPU time, widths 0.2 to 7 % smaller on 17 of 20 jobs with free
  rotation (free-rotation strips: albano 10890 to 10130, trousers 259.1 to 250.9, swim 6233 to 6104, shirts 65.4
  to 63.6; 80 mixed parts on two sheets 1674 to 1644 at 27 against 15 CPU s). June has no rotation limit per
  part: its numbers on such jobs are for another job.
- Fit 2 and Fit 3 spend the whole budget also when all parts fit one sheet: 33 CPU s against 2.8 s of Fit 0 for
  24 parts, for 7 % and 1.5 % less width.
- The engine reads only the bounding box of a sheet outline. Another outline must come as keep-outs, as the
  interfaces send it; 12 rectangles that fill a sheet exactly need two sheets without the exact-fit step of the
  interfaces, in every version.

Done the same day, layouts byte-identical: the pole searches of one part share the outline measurements of the
search tree, the outline deviation stops early, split quadtree cells move their edge lists. Best of three, one
worker, 650 rounds: gear (60 parts, 7200 points) 5.69 to 4.88 CPU s, mix (120 parts, 5200 points) 3.20 to 2.78,
swim 1.04 to 0.98, shirts 0.91 to 0.90. Part preparation on mix: 26 % to 15 % of the samples. What is left of it is
mostly `Polygon::create`, which searches the widest inner circle of every intermediate outline of the
simplification (7.5 %); making that search lazy touches every user of `poi`.

## Direct tests before the quadtree, 2026-12-24

Layouts byte-identical: 22 jobs x 3 seeds with 1 worker, 8 jobs x 2 seeds with 3 workers on 3 threads, 4 jobs with
3 workers on 1 thread; strips, sheets, holes, modes 0, 2 and 3. Processor time, old and new in turn on one core, load 32:

| Job | Before | After | Ratio | Job | Before | After | Ratio |
| --- | ---: | ---: | ---: | --- | ---: | ---: | ---: |
| albano | 3.40 | 1.84 | 0.55 | swim, 4 holes | 2.53 | 1.74 | 0.70 |
| jakobs1 | 3.76 | 2.12 | 0.54 | swim, free rotation | 4.85 | 3.46 | 0.72 |
| marques | 3.27 | 1.88 | 0.58 | 80 rectangles | 3.89 | 2.70 | 0.76 |
| fu | 2.23 | 1.28 | 0.58 | gears, 120 points | 4.83 | 4.02 | 0.82 |
| dagli | 2.89 | 1.76 | 0.61 | long curvy strips | 13.68 | 10.46 | 0.87 |
| mao | 3.51 | 2.23 | 0.64 | shirts x3 (297) | 3.00 | 3.05 | 0.90 |
| trousers | 5.00 | 3.25 | 0.65 | 250 rectangles, 5 sheets | 18.63 | 14.50 | 0.72 |
| gardeyn2 | 3.50 | 2.70 | 0.69 | 150 mixed parts, 3 sheets | 21.54 | 13.69 | 0.68 |
| swim | 4.81 | 3.88 | 0.70 | the same with holes | 20.95 | 14.68 | 0.69 |
| shirts | 4.69 | 3.32 | 0.71 | 60 curvy strips, 3 sheets | 47.74 | 34.67 | 0.71 |
| 250 rectangles, mode 2 | 15.48 | 10.25 | 0.66 | 150 mixed parts, mode 3 | 41.31 | 28.30 | 0.70 |

Before and After are seconds, mean of 3 seeds; Ratio is the median of the pairs (one pair per seed), so it can differ
from After / Before. Shirts x3, gears and curvy strips measured again with 7 pairs at 2000 rounds: 0.89, 0.75, 0.77
(standard error 0.01). All jobs: 235 to 166 s, geometric mean of the ratios 0.68.

- `solver/neighbours.hpp`: most tried positions are decided without the quadtree. A list of boxes sorted by x gives the
  few parts nearby, their eight largest circles a lower bound of the loss, and the outlines are tested edge against edge.
  Contacts within a safety margin, and three or more collisions, still go to the quadtree, because there the last bits
  depend on its order. The list alone brought nothing; the gain came with the lower bound and the four-at-a-time tests.
- `geometry/simd4.hpp`: four numbers at a time with SSE2 or NEON, else plain code. The circle sums use it where it gives
  the bits of the scalar code; builds that may fuse a * b + c (ARM, -march=native) keep the scalar loop there.
- `Polygon::create` returns a copy when one of the last four outlines comes again.
- Gap filling asks the part that clashed last first and does not copy the outline for every grid position.
- `PoleSearch` opens the square with the highest bound first and keeps its squares between the circles of a part. Same circles.
- `PreparedKeepouts`: every pass and attempt on a sheet had covered the same keep-outs with circles again, three quarters of the time
  with 2600 keep-outs on 12 sheets.
- `SheetMap`: a map of the sheet tells most clashes of the gap filling from the inner circles, before the outline is moved. The earlier
  try without gain compared circles pair by pair.
- `compact_left` collects the parts and keep-outs in the box that a slide sweeps once, not all parts of the strip at each of its
  19 trials.

Tried without gain in these tests: boxes as a filter for the quadtree queries; eight circles tested in plain code; a quick yes from the
largest inner circles in the gap filling.

Laying out only parts of 1.5 or 2.5 sheet areas per sheet instead of the whole rest: tried and left out, not proven to be
as good. The largest parts first (1.5 areas): trousers on 4 sheets lost 0.9 points of filled material. Sizes in proportion:
0.4 points lost in the mean. The largest for one sheet, the rest in proportion: 20 % less processor time and -0.10 points
(95 % interval -0.17 to 0.00) on three jobs with six fresh seeds at 4000 rounds. Too few jobs with many sheets to decide.

## Proposed, not done

| Proposal | Gain | Effort | Risk |
| --- | --- | --- | --- |
| Remember for each outline edge the quadtree cell it ended in, and start the next query there | up to 20 % on outlines of many points | 2 to 3 days | medium; needs a randomised test against the plain descent |
| Fewer workers by default (for example 4 to 6) or workers that keep their own layouts | much less CPU for the same wall time, perhaps the same quality | 1 day of measuring | quality question only |
| One sheet: use the whole time budget by default | better layouts for the time asked for | hours | changes results in time mode |
| Sparse update of the pair-loss weights (only pairs that collide) | up to 3 % on some hundred parts | 1 day | low |
| A test in `opennest_job_defects.py` for "stop loses no part" | protects the stop path | half a day | none |

## Keeping it maintainable

- Every speed change is checked by byte-identical layouts; keep that rule. `np_prof --layout` on a handful of jobs
  takes four minutes and catches any change in the arithmetic.
- `bench/np_speed_equiv_test.cpp` compares each geometry shortcut with its plain version on random input (1.2 million
  points, 3 million edges, 20 000 pairs of parts, 2257 restores). A shortcut that is deliberately made wrong fails it.
- The counters cost nothing unless compiled in; add one where a new loop appears.
- `nest_physics_capi.cpp` (1700 lines) mixes the interface, the passes after the nest and the choice of mode. The
  passes (compaction, cavity filling, gap filling, verification) should move into `solver/post_passes.hpp` with one
  shared "stop now" test, since the time-limit errors all came from a pass that did not look at the limit. One day,
  no change in behaviour.
- `greedy_fill` in `solver/driver.hpp` is 200 lines with the stop path inside; the stop path and the cutting into
  sheets are worth their own functions.
- Old compiler warnings remain in `sampler.hpp` (227, 342, 385) and `nest_physics_capi.cpp` (1729); they
  are false alarms about uninitialised values and indentation and were not touched.

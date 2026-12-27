finished

# hides5 and three_sheet_sizes: worse than 2.111

**hides5 is repaired.** Collision, OpenNest2 and Constructive use 11 sheets with all parts in all runs. No job got more sheets, no part is left out.
**three_sheet_sizes is no fault of the solver:** `on_nest_solve` holds its time limit; the benchmark gives OpenNest2 none.

The repair is the commit "OpenNest2: a layout that a limit cut off no longer replaces a finished one" (4 files, 14 lines), the test, the
changelog and a sentence on `--cpu` (now in research/solvers/measuring.md) are commits of their own. Branch: work/hides5, no other name was needed.

## 1. Cause of hides5

The search of OpenNest2 also runs after Collision and Constructive. When a limit ends it, the last layout is cut off with parts missing.
Such a layout has paid for the few sheets it had opened only. A sheet of `hides5` has about 5e7 square millimetres, more than the penalty for
the missing parts, so the cut layout had the better fitness and took the place of finished ones.

Proof, Collision seed 4 on main (log of every layout): 58 of 58 parts, fitness 678 million, again and again; then the limit, 13 of 58 parts,
fitness 360 million, and that one was kept. A whole layout costs 0.13 million steps, the limit is 16 million: it was not too short.
Not the cause: share of time, three attempts, sheet order, unequal sheets.

Bisected on stored results of Collision, seeds 1 to 5, only the search after it:

| version | sheets |
|---|---|
| d1fabcb8^, d1fabcb8, 9163d5e2^ | 11 in all |
| 9163d5e2 "The limit by work holds on large jobs too" | 11, 11, 11, 12 (-1), 12 (-1) |
| main | 11, 11, 12 (-1), 12 (-1), 12 (-1) |

9163d5e2 lets the limit by work end a layout in its middle. Limits by the clock did that before, also in 2.111. The benchmark of 2.111 gives the search
after Collision three generations and no limit, so it never saw it. With the rule of the 2.111 plug-in (at most 3 s) 2.111 also needs 12
sheets in 5 of 5 runs and leaves parts out in 3 (set `2.111_plugin_rule`).

**Rule now:** a layout that was cut off never replaces a finished one; of two that were cut off, the one with fewer parts missing is better.
Without a limit nothing changes (compared with main, see Tests).

## 2. three_sheet_sizes, OpenNest2

Through `on_nest_solve` with `time_limit` 20 it takes 19 to 20 s in all 5 runs, on main and repaired. `bench.py --cpu 20` sets no limit: it looks for
the number of generations that takes about 20 s, and one is the least. Here one generation took 74 to 176 s on main, 43 s with 2.111; ten took
235 s in the first trial run of the benchmark. The longer time per generation comes with the regular rows of equal parts (changelog: up to four times).
I did not see your 252 s exactly.

## 3. bins_shirts, Constructive

8 sheets in 20 of 20 runs (seeds 1 to 20), on main and repaired, and in 5 of 5 with 2.111. The 9 did not come back: chance, or a slower computer.

## Measured

20 s of processor time, one thread, seeds 1 to 5 from left to right, sheets used, (-n) = parts left out. Every layout of main and repaired passed the check.

* Collision: the engine with a time limit of 20 s, then the search after it (up to 16 s more) and the finish. Main and repaired start from the same
  result of the engine, its code did not change. OpenNest2 and Constructive: `on_nest_solve`, else defaults.
* 2.111: its own benchmark with `--cpu 20`, so other budgets; `-` = not run. OpenNest2 there makes many more generations on the bins.

| job | 2.111 | main | repaired | filled main | filled repaired | longest repaired |
|---|---|---|---|---|---|---|
| collision hides5 | 11 in all | 11, 11, 12 (-1), 12 (-1), 12 (-1) | 11 in all | 53.5 | 58.5 |  |
| collision hides1 | 7 in all | 8, 7, 7, 8, 7 | 7 in all | 58.1 | 62.5 |  |
| collision three_sheet_sizes | 2 in all | 2 in all | 2 in all | 68.8 | 68.8 |  |
| collision bins_swim | 5 in all | 5 in all | 5 in all | 62.7 | 62.7 |  |
| collision bins_shirts | 9 in all | 9 in all | 9 in all | 67.6 | 67.6 |  |
| collision bins_trousers | 4 in all | 3 in all | 3 in all | 76.5 | 76.5 |  |
| collision bins_mao | 2 in all | 2 in all | 2 in all | 75.1 | 75.1 |  |
| collision few_strips_straight | - | 7, 7, 7, 7, 6 | 7, 7, 7, 7, 6 | 51.8 | 51.8 |  |
| collision few_strips_curved | - | 7 in all | 7 in all | 63.2 | 63.2 |  |
| collision few_cut_0 | - | 8 in all | 8 in all | 64.8 | 64.8 |  |
| collision few_cut_5 | - | 9 in all | 9 in all | 68.1 | 68.1 |  |
| collision few_cut_10 | - | 8, 8, 9, 8, 9 | 8, 8, 9, 8, 9 | 67.9 | 67.9 |  |
| collision few_cut_10_holes | - | 8 in all | 8 in all | 69.0 | 69.0 |  |
| collision few_marques | - | 5 in all | 5 in all | 78.0 | 78.0 |  |
| opennest2 hides5 | 11 in all | 12 (-1), 11, 11, 11, 12 (-1) | 11 in all | 55.0 | 58.7 | 20 s |
| opennest2 hides1 | 7 in all | 7 in all | 7 in all | 62.2 | 62.2 | 20 s |
| opennest2 three_sheet_sizes | 2 in all | 2 in all | 2 in all | 63.7 | 63.7 | 20 s |
| opennest2 bins_swim | 5 in all | 5 in all | 5 in all | 63.5 | 63.5 | 8 s |
| opennest2 bins_shirts | 9, 9, 8, 8, 9 | 9 in all | 9 in all | 70.1 | 70.1 | 7 s |
| opennest2 bins_trousers | 4 in all | 3 in all | 3 in all | 76.7 | 76.7 | 4 s |
| opennest2 bins_mao | 2 in all | 2 in all | 2 in all | 75.9 | 75.9 | 2 s |
| opennest2 few_strips_straight | - | 6 in all | 6 in all | 64.0 | 64.0 | 18 s |
| opennest2 few_strips_curved | - | 7 in all | 7 in all | 62.5 | 62.6 | 18 s |
| opennest2 few_cut_0 | - | 8 in all | 8 in all | 64.7 | 64.7 | 18 s |
| opennest2 few_cut_5 | - | 9 in all | 9 in all | 67.2 | 67.1 | 18 s |
| opennest2 few_cut_10 | - | 9, 8, 9, 8, 8 | 9, 8, 9, 8, 8 | 67.6 | 67.6 | 18 s |
| opennest2 few_cut_10_holes | - | 8 in all | 8 in all | 69.2 | 69.4 | 19 s |
| opennest2 few_marques | - | 4, 4, 4, 4, 5 | 4, 4, 4, 4, 5 | 82.6 | 82.6 | 18 s |
| constructive hides5 | 12 (-6), 12 (-2), 12 (-2), 8 (-16), 11 (-1) | 11, 11, 12, 11, 12 | 11 in all | 56.8 | 59.0 | 36 s |
| constructive hides1 | 12, 12, 12, 11, 11 | 7 in all | 7 in all | 62.4 | 63.1 | 37 s |
| constructive three_sheet_sizes | 2 in all | 2 in all | 2 in all | 72.8 | 72.9 | 30 s |
| constructive bins_swim | 5 in all | 5 in all | 5 in all | 67.2 | 67.0 | 26 s |
| constructive bins_shirts | 8 in all | 8 in all | 8 in all | 74.3 | 74.3 | 27 s |
| constructive bins_trousers | 3 in all | 3 in all | 3 in all | 82.1 | 82.1 | 20 s |
| constructive bins_mao | 2 in all | 2 in all | 2 in all | 78.0 | 78.5 | 20 s |
| constructive few_strips_straight | - | 7, 7, 7, 7, 6 | 7, 7, 7, 7, 6 | 51.8 | 51.8 | 20 s |
| constructive few_strips_curved | - | 7 in all | 7 in all | 63.2 | 63.2 | 19 s |
| constructive few_cut_0 | - | 8 in all | 8 in all | 64.8 | 64.8 | 20 s |
| constructive few_cut_5 | - | 9 in all | 9 in all | 67.5 | 67.5 | 19 s |
| constructive few_cut_10 | - | 9, 8, 9, 8, 9 | 9, 8, 9, 8, 9 | 66.3 | 66.3 | 19 s |
| constructive few_cut_10_holes | - | 8 in all | 8 in all | 68.9 | 68.9 | 20 s |
| constructive few_marques | - | 4 in all | 4 in all | 83.8 | 83.9 | 20 s |

Constructive goes beyond 20 s by the search after it, which may take as long again (documented); on main it is the same.

OpenNest2 with 100000 generations, so that only the 20 s end it. This is where the fault was worst:

| job | main | repaired | filled main | filled repaired | longest repaired |
|---|---|---|---|---|---|
| opennest2 hides5 | 9 (-15), 6 (-28), 9 (-15), 12 (-6), 6 (-26) | 11 in all | 45.9 | 58.7 | 20 s |
| opennest2 hides1 | 8, 7, 7, 4 (-18), 5 (-20) | 7 in all | 54.5 | 62.3 | 20 s |
| opennest2 three_sheet_sizes | 2 in all | 2 in all | 63.7 | 63.7 | 19 s |
| opennest2 bins_swim | 5 in all | 5 in all | 63.8 | 63.8 | 20 s |
| opennest2 bins_shirts | 9, 8, 8, 8, 8 | 9, 8, 8, 8, 8 | 72.1 | 72.1 | 20 s |
| opennest2 bins_trousers | 4 in all | 4 in all | 68.8 | 68.8 | 20 s |
| opennest2 bins_mao | 2 in all | 2 in all | 76.0 | 76.0 | 18 s |
| opennest2 few_strips_straight | 6 in all | 6 in all | 62.1 | 62.1 | 18 s |
| opennest2 few_strips_curved | 7 in all | 7 in all | 62.7 | 62.7 | 18 s |
| opennest2 few_cut_0 | 8 in all | 8 in all | 64.8 | 64.8 | 18 s |
| opennest2 few_cut_5 | 9 in all | 9 in all | 67.6 | 67.6 | 18 s |
| opennest2 few_cut_10 | 9, 8, 9, 8, 8 | 9, 8, 9, 8, 8 | 67.6 | 67.6 | 18 s |
| opennest2 few_cut_10_holes | 8 in all | 8 in all | 68.9 | 68.9 | 18 s |
| opennest2 few_marques | 5, 4, 4, 4, 4 | 5, 4, 4, 4, 4 | 82.6 | 82.6 | 18 s |

Collision through the whole `on_nest_solve` (500 rounds, `time_limit` 20, `hides1`, `hides5` and the few_* jobs): `hides5` repaired as above, the
other sheets as on main. The limit does not bind the rounds of Collision, as before (up to 33 s on `hides5`).

### After the merge

While this ran, main moved its sources to `src/cpp` and reformatted them. Main (6028cc4d) is merged into this branch, the repair written again in the new
style; the tables above are from before it (main eba71f86). Afterwards, same way of measuring:

| job | main 6028cc4d | merged branch |
|---|---|---|
| collision hides1 | 8, 7, 7, 8, 8 | 7 in all |
| collision hides5 | 11, 11, 12 (-1), 12 (-1), 12 | 11 in all |
| constructive hides1 | 7 in all | 7 in all |
| constructive hides5 | 11, 11, 12, 11, 11 | 11 in all |
| opennest2 hides1 | 7 in all | 7 in all |
| opennest2 hides5 | 11 in all | 11 in all |
| opennest2 three_sheet_sizes | 2 in all | 2 in all |

Raw rows: rows.jsonl (field `set`), rows_2.111.jsonl.

## Tests

`tools/run_tests.py --full`: 53 of 53 passed on the merged branch (3060 s, .NET SDK 8 and 9 of Microsoft), and 51 of 51 before the merge; there
"plug-in, older callers and files" needed a second run, because the .NET SDK of Ubuntu has no Windows Desktop part.

`--full --base origin/main --only "as in the base"`: 3 of 3 passed (base 8516e25b), so without a limit the layouts of the NFP engine are those of main.

New test in `nfp_tests` (part of "nfp regressions", 1 s): fails on main, passes now.

## Not done, and seen beside

* Not tested: Windows, macOS, the browser build, Rhino, Grasshopper; jobs of the source `wood`; held-out jobs (not opened); the strips and the other
  sheet jobs of `dev`; more than one thread in the comparison.
* The browser animation marks a "better" layout by its fitness alone (nfp_web.cpp), so it can still mark a cut one after a stop. The result
  is right.
* `bins_trousers`, OpenNest2: 3 sheets with the default 10 generations, 4 with 100000 in 20 s, on main too. More generations leave less time for the
  exact-fit searches. Not part of this repair.
* g++ 13 gives no warning for the three engines.

## Next step

Merge work/hides5 without cloud/. It holds main up to 6028cc4d; the five later commits (up to 8516e25b) merge without a conflict.

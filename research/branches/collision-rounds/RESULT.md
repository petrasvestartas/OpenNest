finished

# How many rounds OpenNestCollision needs: the default stays 4000, but jobs of one sheet now use them

**More rounds pay where all parts lie on one sheet, and there the solver stopped early.** It makes three passes on the first sheet and ended after the first one
that fitted, with 22 % of its rounds. Now the passes go on. No option, the default stays 4000.

| 33 jobs, 3 seeds, against main with 4000 rounds | gain, points | processor time | jobs worse |
|---|---|---|---|
| 6000 rounds | +0.65 [+0.40, +0.93] | x1.34 | 2 |
| 8000 rounds | +1.30 [+0.88, +1.74] | x1.64 | 2 |
| 11000 rounds | +1.81 [+1.23, +2.46] | x2.41 | 0 |
| **4000 rounds, passes go on (adopted)** | **+1.60 [+1.01, +2.28]** | **x1.13** | **0** |
| the same, seeds 4-6, not used before | +1.58 [+0.99, +2.23] | x1.15 | 0 |

**State: the change is on main (1ecacfae, line for line the one of this branch).** Beside main this branch only has the folder `cloud`, so nothing is left to merge.

No job needs more or fewer sheets in the median with any of them. "About 2 points more with 11000 rounds" is confirmed.

## Signs that were looked at

| sign | tells when more rounds pay? |
|---|---|
| number of parts | no: rank correlation with the gain at 11000 rounds -0.06 (33 jobs) |
| how much the last pass shortened the strip | no: -0.12 (42 solves with three passes); +1.0 points where it brought more than 0.5 %, +1.1 where less |
| all parts fit the sheet after the first pass | yes: 19 jobs gain +2.35 at 11000 rounds for 127 s more in all, the other 14 gain +1.08 for 1480 s more |

So a rule that raises the number of rounds is not needed: 35 to 58 points for 100 s more on jobs of one sheet, about 1 on the others.

## The rule

Fixed before its measurement: adopted if no job needs more sheets in the median, the mean gain over the 33 jobs has its 95 % interval above 0, also against
Collision of main with more rounds and at least the same processor time in total, no job is more than 1 point worse, and seeds 4-6 say the same.
All met. More rounds with at least the same time: 6000 (x1.34 against x1.13), +0.95 [+0.55, +1.41] for the rule. Against 6000 rounds a single job, hides1, is
1.2 behind; the limit of 1 point is read against main with 4000 rounds, where no job is worse.

- In `run_strip`: the passes of a sheet-by-sheet run go on when the layout fits. That holds for the last of several sheets too (+0.27 [+0.11, +0.45] on those jobs).
- A job of one sheet takes about three times as long, in the median 8 s instead of 3 (deer_2 47 instead of 14 s). The others take the same time.
- With a limit in seconds a job of one sheet now uses 65 % of it instead of 22 %.
- `NP_ALL_PASSES=0` or `NP_LEGACY=1` gives the old behaviour, for comparisons: 8 of 8 layouts as main.

## Every job, 4000 to 11000 rounds

`dev`: the public development jobs of `bench.py`, `many`: the jobs with many equal parts of `tools/bench3dm/collision_rows.py` (branch work/rows-collision; stool_x10 is in both and
counted once). Columns 6000 to 11000: difference to 4000. Mean of 3 seeds, one thread, through `on_nest_solve` with default settings.

| job | parts | filled 4000 | 6000 | 8000 | 11000 | sheets (median) | s 4000 | 6000 | 8000 | 11000 |
|---|---|---|---|---|---|---|---|---|---|---|
| many:L60 | 60 | 67.28 | +0.15 | +1.23 | +0.00 | 2/2/2/2 | 53.0 | 80.0 | 83.6 | 133.1 |
| many:Z40mix | 56 | 64.38 | +0.00 | +1.22 | +0.98 | 2/2/2/2 | 107.6 | 164.1 | 194.5 | 267.5 |
| many:tri60mix | 76 | 74.60 | +0.53 | +1.98 | +3.33 | 2/2/2/2 | 9.8 | 14.5 | 19.1 | 30.2 |
| many:U45half | 45 | 64.73 | +0.00 | +0.77 | -0.00 | 1/1/1/1 | 2.8 | 4.7 | 6.0 | 9.2 |
| many:round_T40 | 40 | 64.16 | +0.01 | +1.09 | +1.76 | 1/1/1/1 | 4.2 | 5.8 | 7.7 | 11.5 |
| many:d_L_T30 | 46 | 75.34 | +3.11 | +5.28 | +8.43 | 1/1/1/1 | 2.8 | 3.9 | 5.1 | 7.4 |
| many:Lframe36_sq72 | 108 | 65.38 | +0.62 | -0.33 | +1.50 | 2/2/2/2 | 12.5 | 18.4 | 16.8 | 23.5 |
| dev:swim | 48 | 69.24 | +1.18 | +1.95 | +2.49 | 1/1/1/1 | 2.6 | 3.6 | 4.9 | 7.5 |
| dev:shirts | 99 | 83.49 | +1.17 | +1.67 | +2.02 | 1/1/1/1 | 3.1 | 4.4 | 5.1 | 7.4 |
| dev:trousers | 64 | 85.17 | +0.87 | +1.68 | +2.61 | 1/1/1/1 | 2.6 | 3.5 | 4.1 | 6.0 |
| dev:albano | 24 | 83.34 | +1.03 | +1.70 | +2.05 | 1/1/1/1 | 1.4 | 1.9 | 2.3 | 3.5 |
| many:legs96 | 96 | 63.94 | -0.29 | -0.00 | +0.47 | 2/2/2/2 | 161.9 | 113.0 | 86.6 | 152.2 |
| dev:mao | 20 | 79.29 | +1.45 | +2.58 | +3.14 | 1/1/1/1 | 1.7 | 2.3 | 3.1 | 4.6 |
| dev:marques | 24 | 85.38 | +0.85 | +1.28 | +1.91 | 1/1/1/1 | 1.5 | 2.1 | 2.6 | 3.9 |
| dev:dagli | 30 | 80.64 | +0.87 | +1.24 | +1.26 | 1/1/1/1 | 1.4 | 1.9 | 2.4 | 3.8 |
| dev:shapes1 | 43 | 64.53 | +1.53 | +2.50 | +3.32 | 1/1/1/1 | 2.0 | 2.9 | 3.5 | 5.1 |
| dev:gardeyn2 | 50 | 81.05 | +0.98 | +1.39 | +2.49 | 1/1/1/1 | 3.3 | 5.0 | 6.9 | 10.9 |
| dev:adirondack_chair | 30 | 72.85 | +1.45 | +2.92 | +4.80 | 1/1/1/1 | 2.5 | 3.8 | 4.6 | 7.1 |
| dev:gardeyn9 | 47 | 81.71 | +0.58 | +1.14 | +1.54 | 1/1/1/1 | 7.2 | 11.3 | 13.7 | 22.6 |
| dev:chair | 8 | 30.91 | +0.00 | +0.00 | +0.00 | 1/1/1/1 | 0.7 | 1.0 | 1.2 | 1.9 |
| dev:table | 13 | 62.60 | +0.04 | +0.19 | +0.18 | 1/1/1/1 | 4.9 | 7.3 | 8.8 | 14.7 |
| dev:stepladder | 22 | 49.35 | +0.00 | +0.00 | +0.00 | 1/1/1/1 | 2.0 | 3.0 | 3.7 | 5.8 |
| dev:deer_2 | 26 | 75.75 | +0.86 | +1.34 | +1.58 | 1/1/1/1 | 13.6 | 21.3 | 27.0 | 44.4 |
| dev:knight_armor | 100 | 82.16 | +2.40 | +4.04 | +4.98 | 1/1/1/1 | 5.2 | 7.8 | 9.7 | 15.0 |
| many:stool_x10 | 50 | 63.46 | -0.59 | +2.11 | +2.01 | 2/2/2/2 | 170.7 | 238.6 | 293.8 | 422.6 |
| dev:bins_swim | 48 | 62.72 | +0.00 | +0.00 | +0.00 | 5/5/5/5 | 22.9 | 41.9 | 44.8 | 78.5 |
| dev:bins_shirts | 99 | 67.83 | +0.00 | +0.00 | +0.00 | 9/9/9/9 | 24.8 | 37.5 | 45.1 | 65.3 |
| dev:three_sheet_sizes | 441 | 69.89 | +0.36 | +0.34 | +0.70 | 2/2/2/2 | 63.3 | 91.2 | 122.0 | 168.9 |
| dev:bins_mao | 20 | 71.33 | +0.63 | +2.68 | +3.56 | 2/2/2/2 | 4.5 | 13.3 | 10.1 | 16.0 |
| dev:bins_trousers | 64 | 76.42 | +0.00 | +0.00 | +0.00 | 3/3/3/3 | 19.2 | 25.5 | 30.9 | 48.3 |
| many:boomer50 | 50 | 62.27 | +0.46 | +0.41 | +0.01 | 2/2/2/2 | 222.3 | 324.9 | 404.9 | 657.8 |
| dev:hides1 | 54 | 61.76 | +1.20 | +0.59 | +0.91 | 7/7/7/7 | 71.1 | 116.4 | 140.8 | 217.1 |
| dev:hides5 | 58 | 59.23 | +0.05 | -0.19 | +1.61 | 11/11/11/11 | 129.4 | 148.8 | 251.9 | 275.3 |

- all     6000: mean +0.65 [+0.40, +0.93], better 22, worse 2, worst -0.59, time x1.34, median per job x1.46
- all     8000: mean +1.30 [+0.88, +1.74], better 25, worse 2, worst -0.33, time x1.64, median per job x1.81
- all    11000: mean +1.81 [+1.23, +2.46], better 25, worse 0, worst -0.00, time x2.41, median per job x2.74
- many    6000: mean +0.40 [-0.08, +1.11], better 5, worse 2, worst -0.59, time x1.29, median per job x1.47
- many    8000: mean +1.37 [+0.58, +2.45], better 8, worse 1, worst -0.33, time x1.50, median per job x1.81
- many   11000: mean +1.85 [+0.64, +3.62], better 7, worse 0, worst -0.00, time x2.29, median per job x2.57
- dev     6000: mean +0.76 [+0.51, +1.02], better 17, worse 0, worst +0.00, time x1.43, median per job x1.46
- dev     8000: mean +1.26 [+0.81, +1.73], better 17, worse 1, worst -0.19, time x1.92, median per job x1.82
- dev    11000: mean +1.79 [+1.21, +2.39], better 18, worse 0, worst +0.00, time x2.64, median per job x2.76
- not valid or incomplete: []

## Every job, passes that go on

| job | filled main | on | on - main | sheets (median) | s main | s on |
|---|---|---|---|---|---|---|
| many:L60 | 67.28 | 67.47 | +0.19 | 2/2 | 53.0 | 52.6 |
| many:Z40mix | 64.38 | 64.38 | +0.00 | 2/2 | 107.6 | 104.3 |
| many:tri60mix | 74.60 | 75.41 | +0.81 | 2/2 | 9.8 | 10.7 |
| many:U45half | 64.73 | 67.00 | +2.27 | 1/1 | 2.8 | 12.3 |
| many:round_T40 | 64.16 | 65.77 | +1.62 | 1/1 | 4.2 | 11.4 |
| many:d_L_T30 | 75.34 | 84.15 | +8.81 | 1/1 | 2.8 | 7.8 |
| many:Lframe36_sq72 | 65.38 | 65.79 | +0.41 | 2/2 | 12.5 | 14.2 |
| dev:swim | 69.24 | 72.15 | +2.91 | 1/1 | 2.6 | 7.6 |
| dev:shirts | 83.49 | 85.74 | +2.26 | 1/1 | 3.1 | 7.6 |
| dev:trousers | 85.17 | 87.77 | +2.60 | 1/1 | 2.6 | 6.0 |
| dev:albano | 83.34 | 85.86 | +2.52 | 1/1 | 1.4 | 3.6 |
| many:legs96 | 63.94 | 63.94 | +0.00 | 2/2 | 161.9 | 161.5 |
| dev:mao | 79.29 | 81.59 | +2.29 | 1/1 | 1.7 | 4.8 |
| dev:marques | 85.38 | 87.43 | +2.05 | 1/1 | 1.5 | 3.9 |
| dev:dagli | 80.64 | 82.81 | +2.17 | 1/1 | 1.4 | 4.2 |
| dev:shapes1 | 64.53 | 67.44 | +2.91 | 1/1 | 2.0 | 5.2 |
| dev:gardeyn2 | 81.05 | 84.09 | +3.04 | 1/1 | 3.3 | 10.2 |
| dev:adirondack_chair | 72.85 | 76.64 | +3.79 | 1/1 | 2.5 | 6.8 |
| dev:gardeyn9 | 81.71 | 83.40 | +1.69 | 1/1 | 7.2 | 21.8 |
| dev:chair | 30.91 | 30.91 | +0.00 | 1/1 | 0.7 | 1.8 |
| dev:table | 62.60 | 62.78 | +0.18 | 1/1 | 4.9 | 14.7 |
| dev:stepladder | 49.35 | 49.35 | +0.00 | 1/1 | 2.0 | 6.0 |
| dev:deer_2 | 75.75 | 78.68 | +2.93 | 1/1 | 13.6 | 46.7 |
| dev:knight_armor | 82.16 | 87.16 | +5.01 | 1/1 | 5.2 | 17.7 |
| many:stool_x10 | 63.46 | 64.18 | +0.72 | 2/2 | 170.7 | 171.8 |
| dev:bins_swim | 62.72 | 62.72 | +0.00 | 5/5 | 22.9 | 22.9 |
| dev:bins_shirts | 67.83 | 67.83 | +0.00 | 9/9 | 24.8 | 27.4 |
| dev:three_sheet_sizes | 69.89 | 70.24 | +0.35 | 2/2 | 63.3 | 66.6 |
| dev:bins_mao | 71.33 | 72.29 | +0.96 | 2/2 | 4.5 | 5.2 |
| dev:bins_trousers | 76.42 | 76.42 | +0.00 | 3/3 | 19.2 | 21.5 |
| many:boomer50 | 62.27 | 62.51 | +0.24 | 2/2 | 222.3 | 226.6 |
| dev:hides1 | 61.76 | 61.79 | +0.03 | 7/7 | 71.1 | 73.3 |
| dev:hides5 | 59.23 | 59.28 | +0.05 | 11/11 | 129.4 | 128.5 |

- seeds 1-3, against 4000 rounds: 33 jobs, mean +1.60 [+1.01, +2.28]; one sheet +2.58 [+1.82, +3.51] (19), more sheets +0.27 [+0.11, +0.45] (14); worst many:Z40mix +0.00; more sheets needed: none; not valid or incomplete: 0; time 1139 s and 1287 s, x1.13
- seeds 1-3, against 6000 rounds: 33 jobs, mean +0.95 [+0.55, +1.41]; one sheet +1.61 [+1.12, +2.21] (19), more sheets +0.04 [-0.21, +0.31] (14); worst dev:hides1 -1.17; more sheets needed: none; not valid or incomplete: 0; time 1525 s and 1287 s, x0.84
- seeds 1-3, against 8000 rounds: 33 jobs, mean +0.30 [-0.04, +0.66]; one sheet +0.86 [+0.52, +1.26] (19), more sheets -0.45 [-0.82, -0.09] (14); worst dev:bins_mao -1.72; more sheets needed: none; not valid or incomplete: 0; time 1867 s and 1287 s, x0.69
- seeds 1-3, against 11000 rounds: 33 jobs, mean -0.21 [-0.54, +0.12]; one sheet +0.24 [-0.07, +0.57] (19), more sheets -0.81 [-1.30, -0.36] (14); worst dev:bins_mao -2.60; more sheets needed: none; not valid or incomplete: 0; time 2749 s and 1287 s, x0.47

| job | filled main | on | on - main | sheets (median) | s main | s on |
|---|---|---|---|---|---|---|
| many:L60 | 66.84 | 67.95 | +1.12 | 2/2 | 50.8 | 52.4 |
| many:Z40mix | 64.30 | 64.38 | +0.09 | 2/2 | 105.5 | 106.2 |
| many:tri60mix | 76.45 | 76.90 | +0.45 | 2/2 | 9.8 | 10.6 |
| many:U45half | 62.46 | 67.00 | +4.54 | 1/1 | 2.0 | 8.4 |
| many:round_T40 | 62.53 | 66.80 | +4.27 | 1/1 | 3.8 | 11.0 |
| many:d_L_T30 | 77.44 | 83.56 | +6.12 | 1/1 | 2.7 | 7.2 |
| many:Lframe36_sq72 | 65.49 | 65.49 | +0.00 | 2/2 | 10.5 | 12.1 |
| dev:swim | 70.67 | 72.75 | +2.08 | 1/1 | 2.8 | 8.0 |
| dev:shirts | 83.46 | 85.49 | +2.04 | 1/1 | 2.9 | 7.1 |
| dev:trousers | 86.10 | 88.14 | +2.04 | 1/1 | 2.5 | 5.7 |
| dev:albano | 83.32 | 85.39 | +2.07 | 1/1 | 1.2 | 3.4 |
| many:legs96 | 63.83 | 64.16 | +0.33 | 2/2 | 81.7 | 82.7 |
| dev:mao | 78.12 | 81.37 | +3.25 | 1/1 | 1.6 | 4.5 |
| dev:marques | 85.92 | 88.20 | +2.28 | 1/1 | 1.5 | 5.4 |
| dev:dagli | 81.91 | 82.93 | +1.01 | 1/1 | 1.3 | 3.6 |
| dev:shapes1 | 64.24 | 68.52 | +4.28 | 1/1 | 1.9 | 5.0 |
| dev:gardeyn2 | 80.97 | 83.85 | +2.88 | 1/1 | 3.1 | 9.3 |
| dev:adirondack_chair | 72.83 | 77.26 | +4.43 | 1/1 | 2.0 | 6.0 |
| dev:gardeyn9 | 81.91 | 83.55 | +1.65 | 1/1 | 6.7 | 22.1 |
| dev:chair | 30.91 | 30.91 | +0.00 | 1/1 | 0.6 | 1.7 |
| dev:table | 62.57 | 62.72 | +0.15 | 1/1 | 4.7 | 14.0 |
| dev:stepladder | 49.35 | 49.35 | +0.00 | 1/1 | 1.8 | 5.2 |
| dev:deer_2 | 77.58 | 78.31 | +0.72 | 1/1 | 13.8 | 35.2 |
| dev:knight_armor | 81.67 | 86.84 | +5.17 | 1/1 | 5.2 | 14.8 |
| many:stool_x10 | 63.56 | 63.78 | +0.22 | 2/2 | 141.7 | 146.2 |
| dev:bins_swim | 62.33 | 62.33 | +0.00 | 5/5 | 22.1 | 23.6 |
| dev:bins_shirts | 67.13 | 67.13 | +0.00 | 9/9 | 22.7 | 24.7 |
| dev:three_sheet_sizes | 70.13 | 70.47 | +0.34 | 2/2 | 57.8 | 62.9 |
| dev:bins_mao | 72.39 | 72.61 | +0.22 | 2/2 | 3.8 | 4.6 |
| dev:bins_trousers | 76.51 | 76.51 | +0.00 | 3/3 | 15.5 | 16.6 |
| many:boomer50 | 62.79 | 63.06 | +0.27 | 2/2 | 221.5 | 228.0 |
| dev:hides1 | 62.69 | 62.89 | +0.20 | 7/7 | 79.0 | 82.0 |
| dev:hides5 | 59.07 | 59.07 | +0.00 | 11/11 | 100.1 | 104.0 |

- seeds 4-6, against 4000 rounds: 33 jobs, mean +1.58 [+0.99, +2.23]; one sheet +2.58 [+1.79, +3.39] (19), more sheets +0.23 [+0.10, +0.40] (14); worst many:Lframe36_sq72 +0.00; more sheets needed: none; not valid or incomplete: 0; time 984 s and 1134 s, x1.15

## Tested
- `tools/run_tests.py --full` on this branch with main up to 8557e6c8: 78 passed, 0 failed, 0 not run.
- Measured again after main was reformatted and moved (8557e6c8), seeds 1-3: the same gains, +1.60 [+1.01, +2.28], one sheet +2.58, more sheets +0.27, none worse
  (rows in work/rows-collision, `cloud/collision_after_merge.jsonl`).
- New in `near_fit_test.py`: four jobs of small parts take less of the sheet with all passes than with one, and no more than their rounds.
- 0 warnings with GCC 13.3 and Clang 18.1 (`nfp_nest`, `nest_physics`).
- Every layout was checked by `layout_validator.py`: all valid, all parts placed.
- Together with work/rows-collision: the quick set of `run_tests.py` passed, 77 of 77.

## Not tested
- The held-out jobs were not opened. Jobs of the source `wood` are not public and were left out.
- Rhino and Grasshopper themselves, Windows and macOS builds, the browser solvers (their files are not rebuilt). Limits in seconds only by `near_fit_test.py`.
- Fit 2 and 3, start layouts and part priorities do not use the rule and were not measured.

## Recommendation
Leave the default at 4000; the change is on main. With the rows of work/rows-collision, on main since 8be82a90, both give +2.09 [+1.43, +2.84] on the 33 jobs, none worse.
Who wants a denser layout on several sheets can still type more.

## Files
`cloud/collision.jsonl`: a line per solve (label main, on = passes go on; rows and both belong to the other branch). `passes.jsonl`: width of the strip after every pass.
`summary_rounds.py` and `summary_passes.py` print the tables. `measure.py` and `passes.py` make the rows; they need `collision_rows.py`, so run them in work/rows-collision or after the merge.

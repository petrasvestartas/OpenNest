finished

# Regular rows after OpenNestCollision: adopted

The search of OpenNest2 that follows Collision ran only when parts were left out or a sheet could be saved. Now a job with many equal parts (six or more
copies, no rectangle, a quarter of a sheet or of what is used) also gets three generations of it with regular rows, when only the rest can grow. The better
layout stays. It switches by itself. Main is merged in up to 1ecacfae, which has the change of work/collision-rounds already.

**On main as it is now: +1.62 points [+0.53, +3.11] on the ten jobs with many equal parts, the 23 other jobs keep their layouts exactly, 3 % more time.**

Rule, fixed before the measurement: adopted if no job needs more sheets in the median of the seeds, the mean paired gain on the
jobs with many equal parts is at least +1 point with its 95 % interval above 0, and the other jobs stay the same.

| condition | without the change of work/collision-rounds | with it, as main is now | |
|---|---|---|---|
| no job needs more sheets | 0 of 33 | 0 of 33 | met |
| mean gain, 10 jobs with many equal parts, against more rounds in the same time | +1.77 [+0.22, +3.45] | +1.49 [+0.13, +3.06] | met |
| the same against 4000 rounds | +2.15 [+0.84, +3.73] | +1.62 [+0.53, +3.11] | met |
| the other 23 jobs stay the same | 21 same layouts; shirts +0.37, trousers +0.34 | 23 same layouts | met |

How it was read, fixed before: gain = `filled` of `rows` minus `filled` of `equal`; one number per job (mean of 3 seeds), interval = bootstrap over the jobs;
the ten jobs of `collision_rows.py` and the other 23 public development jobs of `bench.py` (the 24th, stool_x10, is one of the ten). Every solve
goes through `on_nest_solve` with default settings, one thread, limits by work.
- plain = main with 4000 rounds, rows = this branch with 4000 rounds, equal = main with so many rounds that it has the processor time of rows
- A few rounds more or less give another layout, so the comparison in the same time is noisy for one job, also where rows and plain are the same layout.

## Measured again after main was reformatted and moved (8557e6c8)

rows = main and the rows, passes = main and the change of work/collision-rounds, both = as it is on main with this branch. Seeds 1-3, 4000 rounds.

| job | main | rows | passes | both | sheets (median) | s main | rows | passes | both |
|---|---|---|---|---|---|---|---|---|---|
| many:L60 | 67.28 | 67.28 | 67.47 | 67.47 | 2/2/2/2 | 39.3 | 40.4 | 40.3 | 41.3 |
| many:Z40mix | 64.38 | 66.97 | 64.38 | 66.97 | 2/2/2/2 | 78.8 | 80.1 | 78.9 | 81.2 |
| many:tri60mix | 74.60 | 77.68 | 75.41 | 77.68 | 2/2/2/2 | 7.4 | 8.4 | 8.1 | 9.2 |
| many:U45half | 64.73 | 68.25 | 67.00 | 68.42 | 1/1/1/1 | 2.1 | 2.3 | 9.8 | 10.0 |
| many:round_T40 | 64.16 | 66.93 | 65.77 | 66.93 | 1/1/1/1 | 3.0 | 3.3 | 8.7 | 9.3 |
| many:d_L_T30 | 75.34 | 75.34 | 84.15 | 84.15 | 1/1/1/1 | 2.1 | 2.9 | 6.0 | 6.8 |
| many:Lframe36_sq72 | 65.38 | 73.22 | 65.79 | 73.22 | 2/2/2/2 | 9.9 | 11.4 | 11.3 | 12.9 |
| dev:swim | 69.24 | 69.24 | 72.15 | 72.15 | 1/1/1/1 | 2.0 | 2.0 | 5.8 | 5.8 |
| dev:shirts | 83.49 | 83.86 | 85.74 | 85.74 | 1/1/1/1 | 2.3 | 2.9 | 5.8 | 6.4 |
| dev:trousers | 85.17 | 85.51 | 87.77 | 87.77 | 1/1/1/1 | 2.0 | 2.7 | 4.5 | 5.2 |
| dev:albano | 83.34 | 83.34 | 85.86 | 85.86 | 1/1/1/1 | 1.0 | 1.0 | 2.8 | 2.8 |
| dev:mao | 79.29 | 79.29 | 81.59 | 81.59 | 1/1/1/1 | 1.3 | 1.2 | 3.6 | 3.6 |
| many:legs96 | 63.94 | 63.94 | 63.94 | 63.94 | 2/2/2/2 | 123.7 | 125.2 | 122.9 | 126.5 |
| dev:marques | 85.38 | 85.38 | 87.43 | 87.43 | 1/1/1/1 | 1.1 | 1.1 | 3.0 | 3.0 |
| dev:dagli | 80.64 | 80.64 | 82.81 | 82.81 | 1/1/1/1 | 1.0 | 1.0 | 3.2 | 3.3 |
| dev:shapes1 | 64.53 | 64.53 | 67.44 | 67.44 | 1/1/1/1 | 1.5 | 1.4 | 4.0 | 4.1 |
| dev:gardeyn2 | 81.05 | 81.05 | 84.09 | 84.09 | 1/1/1/1 | 2.4 | 2.4 | 7.8 | 7.9 |
| dev:adirondack_chair | 72.85 | 72.85 | 76.64 | 76.64 | 1/1/1/1 | 1.9 | 1.9 | 5.2 | 5.3 |
| dev:gardeyn9 | 81.71 | 81.71 | 83.40 | 83.40 | 1/1/1/1 | 5.4 | 5.3 | 16.7 | 16.8 |
| dev:chair | 30.91 | 30.91 | 30.91 | 30.91 | 1/1/1/1 | 0.5 | 0.5 | 1.3 | 1.3 |
| dev:table | 62.60 | 62.60 | 62.78 | 62.78 | 1/1/1/1 | 3.7 | 3.7 | 11.3 | 11.3 |
| dev:stepladder | 49.35 | 49.35 | 49.35 | 49.35 | 1/1/1/1 | 1.5 | 1.5 | 4.5 | 4.5 |
| dev:knight_armor | 82.16 | 82.16 | 87.16 | 87.16 | 1/1/1/1 | 4.0 | 3.9 | 12.5 | 12.5 |
| dev:deer_2 | 75.75 | 75.75 | 78.68 | 78.68 | 1/1/1/1 | 10.2 | 10.0 | 35.4 | 35.5 |
| dev:bins_swim | 62.72 | 62.72 | 62.72 | 62.72 | 5/5/5/5 | 17.6 | 18.6 | 17.8 | 19.1 |
| many:stool_x10 | 63.46 | 63.57 | 64.18 | 64.18 | 2/2/2/2 | 127.6 | 129.7 | 129.2 | 132.4 |
| dev:bins_shirts | 67.83 | 67.83 | 67.83 | 67.83 | 9/9/9/9 | 19.4 | 20.5 | 19.6 | 21.0 |
| dev:bins_trousers | 76.42 | 76.42 | 76.42 | 76.42 | 3/3/3/3 | 14.8 | 15.2 | 15.0 | 15.6 |
| dev:bins_mao | 71.33 | 71.33 | 72.29 | 72.29 | 2/2/2/2 | 3.4 | 3.4 | 4.0 | 3.9 |
| dev:three_sheet_sizes | 69.89 | 69.89 | 70.24 | 70.24 | 2/2/2/2 | 47.8 | 51.2 | 49.7 | 54.1 |
| many:boomer50 | 62.27 | 63.88 | 62.51 | 63.88 | 2/2/2/2 | 168.4 | 170.1 | 171.2 | 175.0 |
| dev:hides1 | 62.59 | 62.59 | 62.63 | 62.63 | 7/7/7/7 | 51.9 | 51.7 | 52.7 | 52.6 |
| dev:hides5 | 59.23 | 59.23 | 59.28 | 59.28 | 11/11/11/11 | 96.9 | 95.8 | 97.9 | 97.3 |

| new - old | jobs | gain, points | worst job | same layouts | jobs with more sheets | s old | s new |
|---|---|---|---|---|---|---|---|
| rows - main | many equal parts (10) | +2.15 [+0.84, +3.73] | many:L60 +0.00 | 13 of 30 | 0 | 562 | 574 |
| rows - main, time of rows | many equal parts (10) | +1.77 [+0.22, +3.45] | many:d_L_T30 -2.57 | 5 of 30 | 0 | 624 | 574 |
| rows - main | others (23) | +0.03 [+0.00, +0.08] | dev:swim +0.00 | 66 of 69 | 0 | 294 | 299 |
| passes - main | all (33) | +1.60 [+1.01, +2.28] | many:Z40mix +0.00 | 28 of 99 | 0 | 856 | 971 |
| passes - main | one sheet (19) | +2.58 [+1.81, +3.52] | dev:chair +0.00 | 8 of 57 | 0 | 49 | 152 |
| passes - main | more sheets (14) | +0.27 [+0.11, +0.45] | many:Z40mix +0.00 | 20 of 42 | 0 | 807 | 819 |
| both - main | all (33) | +2.09 [+1.43, +2.84] | many:legs96 +0.00 | 25 of 99 | 0 | 856 | 998 |
| both - passes | many equal parts (10) | +1.62 [+0.53, +3.11] | many:L60 +0.00 | 15 of 30 | 0 | 587 | 605 |
| both - passes, time of both | many equal parts (10) | +1.49 [+0.13, +3.06] | many:d_L_T30 -2.05 | 5 of 30 | 0 | 716 | 605 |
| both - passes | others (23) | +0.00 [+0.00, +0.00] | dev:swim +0.00 | 69 of 69 | 0 | 384 | 393 |

Not valid or parts left out: 0 of 516

## First measurement, on main before that (eba71f86)

The layouts of main, rows, passes and both are as above, but for hides1; "equal" differs. There `equal` missed the time on legs96 (9 s instead of 177), so its +1.55 [+0.03, +3.21] is replaced by
the +1.77 above.

### Jobs with many equal parts

| job | filled plain | rows | equal | rows - plain | rows - equal | sheets (median) | s plain | rows | equal | same layout as plain |
|---|---|---|---|---|---|---|---|---|---|---|
| L60 | 67.28 | 67.28 | 66.77 | +0.00 | +0.51 | 2/2/2 | 53.0 | 56.8 | 55.5 | 3/3 |
| Z40mix | 64.38 | 66.97 | 64.38 | +2.59 | +2.59 | 2/2/2 | 107.6 | 111.6 | 99.1 | 1/3 |
| tri60mix | 74.60 | 77.68 | 76.45 | +3.07 | +1.23 | 2/2/2 | 9.8 | 11.4 | 11.3 | 0/3 |
| U45half | 64.73 | 68.25 | 64.73 | +3.52 | +3.52 | 1/1/1 | 2.8 | 3.0 | 3.0 | 1/3 |
| round_T40 | 64.16 | 66.93 | 64.24 | +2.78 | +2.69 | 1/1/1 | 4.2 | 4.4 | 4.5 | 0/3 |
| d_L_T30 | 75.34 | 75.34 | 78.08 | +0.00 | -2.75 | 1/1/1 | 2.8 | 3.8 | 3.9 | 3/3 |
| Lframe36_sq72 | 65.38 | 73.22 | 66.00 | +7.84 | +7.22 | 2/2/2 | 12.5 | 14.4 | 13.6 | 0/3 |
| legs96 | 63.94 | 63.94 | 64.18 | +0.00 | -0.25 | 2/2/2 | 161.9 | 176.5 | 9.4 | 3/3 |
| stool_x10 | 63.46 | 63.57 | 63.35 | +0.12 | +0.22 | 2/2/2 | 170.7 | 182.7 | 176.0 | 2/3 |
| boomer50 | 62.27 | 63.88 | 63.32 | +1.60 | +0.56 | 2/2/2 | 222.3 | 233.7 | 221.5 | 0/3 |

- rows - plain: mean +2.15 [+0.84, +3.73] over 10 jobs, without the best two +1.27, worst +0.00
- rows - equal: mean +1.55 [+0.03, +3.21] over 10 jobs, without the best two +0.60, worst -2.75
- plain: not valid 0, parts left out 0, of 60; 4133 s
- rows: not valid 0, parts left out 0, of 30; 2395 s
- equal: not valid 0, parts left out 0, of 30; 1793 s

### The other development jobs

| job | filled plain | rows | equal | rows - plain | rows - equal | sheets (median) | s plain | rows | equal | same layout as plain |
|---|---|---|---|---|---|---|---|---|---|---|
| swim | 69.24 | 69.24 | 69.26 | +0.00 | -0.02 | 1/1/1 | 2.6 | 2.5 | 2.6 | 3/3 |
| shirts | 83.49 | 83.86 | 84.41 | +0.37 | -0.55 | 1/1/1 | 3.1 | 3.9 | 3.7 | 1/3 |
| trousers | 85.17 | 85.51 | 85.95 | +0.34 | -0.44 | 1/1/1 | 2.6 | 3.5 | 3.4 | 2/3 |
| albano | 83.34 | 83.34 | 84.07 | +0.00 | -0.72 | 1/1/1 | 1.4 | 1.4 | 1.6 | 3/3 |
| mao | 79.29 | 79.29 | 79.29 | +0.00 | +0.00 | 1/1/1 | 1.7 | 1.7 | 1.7 | 3/3 |
| marques | 85.38 | 85.38 | 85.11 | +0.00 | +0.27 | 1/1/1 | 1.5 | 1.5 | 1.5 | 3/3 |
| dagli | 80.64 | 80.64 | 80.70 | +0.00 | -0.06 | 1/1/1 | 1.4 | 1.3 | 1.4 | 3/3 |
| shapes1 | 64.53 | 64.53 | 64.61 | +0.00 | -0.08 | 1/1/1 | 2.0 | 2.1 | 2.1 | 3/3 |
| gardeyn2 | 81.05 | 81.05 | 81.11 | +0.00 | -0.06 | 1/1/1 | 3.3 | 3.2 | 3.1 | 3/3 |
| adirondack_chair | 72.85 | 72.85 | 72.84 | +0.00 | +0.01 | 1/1/1 | 2.5 | 2.5 | 2.4 | 3/3 |
| gardeyn9 | 81.71 | 81.71 | 81.72 | +0.00 | -0.01 | 1/1/1 | 7.2 | 7.1 | 7.1 | 3/3 |
| chair | 30.91 | 30.91 | 30.91 | +0.00 | +0.00 | 1/1/1 | 0.7 | 0.7 | 0.7 | 3/3 |
| table | 62.60 | 62.60 | 62.60 | +0.00 | +0.00 | 1/1/1 | 4.9 | 4.9 | 4.8 | 3/3 |
| stepladder | 49.35 | 49.35 | 49.35 | +0.00 | +0.00 | 1/1/1 | 2.0 | 2.0 | 2.0 | 3/3 |
| deer_2 | 75.75 | 75.75 | 75.79 | +0.00 | -0.05 | 1/1/1 | 13.6 | 13.5 | 13.2 | 3/3 |
| knight_armor | 82.16 | 82.16 | 82.28 | +0.00 | -0.13 | 1/1/1 | 5.2 | 5.2 | 5.6 | 3/3 |
| bins_swim | 62.72 | 62.72 | 62.72 | +0.00 | +0.00 | 5/5/5 | 22.9 | 25.2 | 25.3 | 3/3 |
| bins_shirts | 67.83 | 67.83 | 67.83 | +0.00 | +0.00 | 9/9/9 | 24.8 | 27.9 | 27.3 | 3/3 |
| three_sheet_sizes | 69.89 | 69.89 | 69.70 | +0.00 | +0.19 | 2/2/2 | 63.3 | 73.8 | 69.0 | 3/3 |
| bins_mao | 71.33 | 71.33 | 71.33 | +0.00 | +0.00 | 2/2/2 | 4.5 | 4.6 | 4.5 | 3/3 |
| bins_trousers | 76.42 | 76.42 | 76.42 | +0.00 | +0.00 | 3/3/3 | 19.2 | 21.4 | 19.5 | 3/3 |
| hides1 | 61.76 | 61.76 | 61.54 | +0.00 | +0.22 | 7/7/7 | 71.1 | 73.4 | 78.0 | 3/3 |
| hides5 | 59.23 | 59.23 | 58.45 | +0.00 | +0.78 | 11/11/11 | 129.4 | 133.4 | 164.4 | 3/3 |

- rows - plain: mean +0.03 [+0.00, +0.08] over 23 jobs, without the best two +0.00, worst +0.00
- rows - equal: mean -0.03 [-0.14, +0.09] over 23 jobs, without the best two -0.08, worst -0.72
- plain: not valid 0, parts left out 0, of 138; 2237 s
- rows: not valid 0, parts left out 0, of 69; 1250 s
- equal: not valid 0, parts left out 0, of 69; 1335 s

### The measurement of `collision_rows.py` itself

It calls Collision and the exact fit without the search for fewer sheets, 10 jobs, 3 seeds, 3 runs side by side (`cloud/collision_rows.jsonl`): against Collision in
the same time +1.90 points in the mean of the medians, 6 jobs better, 2 worse (L60 -2.0, d_L_T30 -3.7, where the rows bring nothing and a few more rounds found another
layout), 0.73 without the best two. All layouts valid, no part left out.

## Tested
- `tools/run_tests.py --full` on this branch with main up to 1ecacfae: 84 passed, 0 failed, 0 not run.
- The build of that state gives the layouts of the measurement "both": 24 of 24 on 12 jobs, 2 seeds.
- New in `solve_test.py`: 45 equal parts on one sheet get a larger rest from the rows, 5 equal parts are not tried. It fails on main.
- 0 warnings with GCC 13.3 and Clang 18.1 (`nfp_nest`, `nest_physics`).
- Every layout of the measurement was checked by `layout_validator.py`: all valid, all parts placed. Same layouts as main where no rows are tried.

## Not tested
- The held-out jobs were not opened. Jobs of the source `wood` are not public and were left out.
- Rhino and Grasshopper themselves, Windows and macOS builds, the browser solvers (their files are not rebuilt).
- Seeds: 3 per job. The rows were not measured with typed time limits, nor with several batches.

## Recommendation
The change is on main since 8be82a90; the C++ sources there are the same as here, so only the folder `cloud` is left on this branch. No function of the C interface is new; bit 4 of `on_nfp_settings.tidy` is, and old callers never set it.
Weak point: on L60, d_L_T30, legs96 and stool_x10 the rows bring nothing beside the change that is on main, and cost 1 to 4 s.

## Files
`cloud/collision_after_merge.jsonl`: a line per solve of the second measurement, `summary_after_merge.py` prints its tables. `collision.jsonl`: the first one (label main, rows,
on = passes, both), with `summary_rows.py`, `summary_both.py`, `summary_rounds.py` and `summary_passes.py`. `measure.py` makes the rows. `passes.jsonl`: width of the strip after
every pass at 4000 rounds, from `passes.py`. `collision_rows.jsonl`: from `tools/bench3dm/collision_rows.py`.

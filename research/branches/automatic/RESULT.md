finished

**Do not merge: neither rule is met, so no code was made ready.** This branch still holds the prototype and the measuring kit.

## Automatic: not worth a fourth choice

44 new jobs, 3 seeds, 1848 rows, no failed run, every layout valid. The rule was fixed before the first row and not changed.

| Condition | 20 s | 40 s | |
|---|---|---|---|
| Automatic minus the best single solver of the kind, all jobs | +0.08 [-0.39, +0.61] | +0.67 [-0.15, +2.01] | interval above 0 at 20 s: **not met**; mean above 0 at 40 s: met |
| sheets in total (mean of the seeds), Automatic / opponent | 113.0 / 112.67 | 112.33 / 113.0 | not more at either time: **not met** at 20 s |
| every layout valid | yes | yes | met |

Points in the mean:

| Solver | 20 s, several sheets (26) | 20 s, one sheet (18) | 40 s, several sheets (26) | 40 s, one sheet (18) |
|---|---|---|---|---|
| Automatic | 70.34 | 77.40 | 70.80 | 79.09 |
| OpenNest2 | **70.14** | 72.60 | 70.34 | 72.71 |
| Collision | 69.22 | **77.49** | 69.72 | **77.67** |
| Constructive | 70.08 | 72.57 | 70.59 | 73.51 |
| Collision, no search after it | 67.71 | 76.99 | 67.97 | 76.81 |
| Constructive, no search after it | 70.03 | 72.92 | **70.65** | 73.19 |
| Automatic minus the opponent (bold) | +0.20 [-0.17, +0.58] | -0.09 [-1.10, +1.13] | +0.15 [-0.04, +0.39] | +1.42 [-0.53, +4.50] |

- At 40 s the mean hangs on one job: `ps_20240911` gives +24.1, without it the mean over the other jobs is +0.13. The median is 0 at both times.
  Against the opponent Automatic is better on 16, equal on 11 and worse on 17 jobs at 20 s; 10, 15 and 19 at 40 s.
- Worst jobs: `g_lsheet_one` -5.88 at 20 s and -2.77 at 40 s, `g_brackets_many` -1.55 at 20 s.
- For somebody who takes one solver for every job, Automatic is better in the mean: at 20 s +2.08 [+0.96, +3.51] over OpenNest2, +2.13 [+0.14, +4.09]
  over Constructive, +0.63 [-0.03, +1.34] over Collision (not proven); at 40 s +2.88, +2.40 and +1.22, all three intervals above 0. This is not the rule.
- Against the pair, Collision and Constructive with half the time each: -0.34 [-1.63, +0.43] at 20 s, +0.41 [+0.18, +0.65] at 40 s.
- Layout kept in Automatic (132 solves each): Constructive 54, Collision 42, the quick OpenNest2 search 36 at 20 s; 61, 42 and 29 at 40 s.
- Longest solve of Automatic 20.6 and 40.6 s. Collision and Constructive with the search for exact rows: up to 27.2 s at 20 s, 44.0 and 46.9 s at 40 s.
- Parts left out: only 7 in `ps_20260205_2`, the same with every solver.

Recommendation: no fourth choice. The simple advice does as well: Collision when everything fits one sheet, else OpenNest2 or Constructive.

## A real time limit for Constructive: not adopted

31 public jobs of `dev` and `few`, 3 seeds, 10 and 20 s, Constructive, one thread. 186 rows a side, no failed run, every layout valid.

| | 10 s | 20 s | rule |
|---|---|---|---|
| median of the paired differences | 0.00 | 0.00 | not below -0.2: met |
| jobs with more sheets in the median | `hides5`, 11 to 12 | none | none: **not met** |
| mean difference in points | +0.29 | -1.77 | reported only |
| worst job | `hides5` -6.33 | `gardeyn2` -33.48 | reported only |
| processor time in the mean, before / with the limit | 11.3 / 9.9 s | 21.0 / 19.1 s | reported only |
| longest solve, before / with the limit | 21.7 / 14.4 s | 38.1 / 20.8 s | reported only |
| solves more than 10 % over the time, of 93 | 21 / 3 | 21 / 0 | reported only |
| parts left out in all rows | 1 / 9 | 0 / 0 | reported only |

- `hides5` at 10 s needs the overtime: about 21 s before, 13 to 14 s with the limit, and then 2 to 4 of its 58 parts are left out.
  With the limit it still runs 30 to 40 % over the time.
- The losses at 20 s are on strips: `gardeyn2` (two seeds 80 to 30 points), `gardeyn9` (80 to 69, it took 36 to 38 s before), `deer_2` (53.8 to 44.7,
  all seeds). `deer_2` and `gardeyn2` used no overtime before. A likely cause, not examined: the solver gets 75 % of the time first and then goes on.
- Repeated once, not counted (`repeat_old.jsonl`, `repeat_new.jsonl`): `hides5` (new side), `deer_2` and `gardeyn2` (seed 2, both sides). The losses came back.
- The two `wood` jobs of the set (`few`) are not public and were skipped. More jobs could not have turned the result: one job with more sheets is enough.
  For this `score_limit.py` asks for 186 rows instead of 198, changed before the first row.

Recommendation: do not merge the prototype. The limit holds well at 20 s, but costs a sheet on one job and much length on some strips.

## Run and not run

- Run: the three libraries of each of the three builds with GCC, the check of six runs, all commands of `HANDOVER.md`. Machine: 4 cores, 4 runs side by side,
  processor clock. The sum of the 44 jobs is the one in `HANDOVER.md`; four downloads failed (404), no job uses them.
- Not done, because no rule is met: `solve_automatic` split up, new tests, `tools/run_tests.py --full`, the check for warnings with GCC and Clang, the merge
  of origin/main. **No test suite was run**, neither here nor on `work/constructive-limit`.
- The held-out jobs were not opened. Python was 3.12.

Files: `big.jsonl`, `limit_old.jsonl`, `limit_new.jsonl` (rows), `score.txt`, `score_limit.txt` (output of the two scripts), `check.jsonl`.

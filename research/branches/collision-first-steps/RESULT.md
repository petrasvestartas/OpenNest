finished

# Larger first steps in OpenNestCollision: left out, the switch is gone

**No rule goes into the engine. `NP_EXPL_STEP0` and its code are removed; the layouts are those of main (f987c889), 75 of 75.**

## Why
| iterations | gain on the 44 new jobs, main of today [95 %] | time | conditions fixed beforehand |
|---|---|---|---|
| 500 | +0.55 [+0.08, +1.08] | 0.960 | met |
| 1000 | +0.37 [+0.11, +0.70] | 0.975 | met |
| 2000 | (old base) +0.75 [+0.01, +1.44] | 1.013 | not met, a job with more sheets |
| 4000, the default | (old base) +0.43 [-0.13, +1.06] | 1.066 | not met |

By the letter of the conditions the rule could stay for 500 and 1000 iterations. **It is left out all the same, a decision made after these results**, because of what the
full test then showed: `whole solve` needed a second sheet for 45 equal parts that lie on one with the old engine. Looked at more closely, 10 jobs of equal parts
that nearly fill a sheet, 6 seeds each (`equal_parts.jsonl`):

| iterations | one sheet more | one sheet less | runs |
|---|---|---|---|
| 500 | 4 | 0 | 60 |
| 1000 | 3 | 0 | 60 |

`l48` needs two sheets instead of one in the median at 500 iterations. The 44 jobs hold no such case. A sheet costs much more than half a point,
and the gain was only for numbers of iterations below the default.

## What changed in the engine
`solver/optimizer.hpp` and `solver/job/switches.hpp` without the switch, its lines in `HOW_IT_WORKS.md`, and two values in `solver/sampler.hpp` with a start value
(GCC warned). Nothing else.

## Tested
- Same layouts as main: 75 of 75 jobs with 1000 iterations.
- 0 warnings with GCC 13 and Clang 18 (`-O3 -Wall -Wextra`).
- `python3 tools/run_tests.py --full`: 84 of 85 passed. `plug-in, older callers and files` failed: its second half, `gh2_test`, stops at a version conflict of
  NuGet (RhinoCommon 8 and 9) before a test starts, as with the untouched old base. **gh2_test therefore did not run.**
- Both branches merged with main 06c9416a: 75 of 75 layouts are those of main.

Not tested: Windows, macOS, ARM, Rhino, Grasshopper. The held-out jobs and the jobs of `wood` were not opened.

## Recommendation
Merge without `cloud/`; it is a clean-up only. The speed work is on `work/collision-speed`: 21 % less time, same layouts. Both merge together with a conflict in
`cloud/RESULT.md` only. The entry for the experiment log on the branch `research` is `cloud/experiment_log_E17.md`.

# The first measurement, on the old base 3b6695cb

## Confirmation, once, on the 44 new jobs (3 seeds, one thread, paired with the old engine)

| mode | iterations | variant | gain, points of filled material [95 %] | time | jobs with more sheets or parts left out | conditions |
|---|---|---|---|---|---|---|
| engine | 500 | 0.85 of the iterations | +1.09 [+0.44, +1.82] | 0.956 | none | **met** |
| engine | 1000 | 0.85 | +1.18 [+0.55, +1.92] | 0.973 | none | **met** |
| engine | 1000 | 0.9 | +1.04 [+0.38, +1.79] | 0.969 | none | **met** |
| engine | 2000 | 0.85 | +0.75 [+0.01, +1.44] | 1.013 | g_limits_one | not met |
| engine | 4000 | 0.85 | +0.43 [-0.13, +1.06] | 1.066 | none | not met |
| engine | 4000 | 0.8 | +0.46 [-0.04, +1.04] | 0.998 | none | not met |
| whole solve | 4000 | 0.85 | +0.40 [-0.15, +1.02] | 1.063 | none | not met |
| whole solve | 4000 | 0.8 | +0.52 [+0.00, +1.12] | 0.999 | none | the engine alone fails, so not met |

Without the four outlines of the old log: +1.05 (500), +1.14 (1000), +0.63 (2000), +0.23 (4000), all with 0.85. The median gain over the jobs is 0 in
every row: the mean comes from fewer than half of the jobs (18 to 20 better, 3 to 11 worse), the others stay as they were.

## Choice on the development jobs (31 jobs, 3 seeds; time at most +5 %)

| iterations | first step 2 %, only without a layout | gain | time | other variants within the time |
|---|---|---|---|---|
| 500 | x 0.85 | +1.12 [+0.61, +1.66] | 0.921 | +0.87 to +1.12 |
| 1000 | x 0.85 | +1.39 [+0.79, +2.07] | 0.895 | +1.10 to +1.62 (x 0.9) |
| 2000 | x 0.85 | +1.30 [+0.76, +1.89] | 0.968 | +0.68 to +1.17 |
| 4000 | x 0.85 | +1.00 [+0.56, +1.47] | 0.894 | +0.69 to +1.01 (x 0.8) |
| 4000, whole solve | x 0.85 | +1.05 [+0.62, +1.50] | 1.038 | +1.01 (x 0.8) |

1, 2 and 4 % were compared, in every pass and only in a pass without a layout. `python3 cloud/evaluate.py cloud/stage1.jsonl` prints all rows.
All 8123 stored layouts are valid.

## Departures from the plan, and why (DECISIONS.md, written before stage 2 and 3)
- One factor, 0.85, instead of one per number of iterations; for 1000 and 4000 the variant of the text ran as well and both had to pass.
- The first round at 500 iterations was worthless and was repeated: fewer than 500 iterations switch the engine to its preview, so the variants
  ran with 12 circles and 4 attempts. The rows are kept in a file of their own.
- The third round on the development jobs was planned after the density of the first two was known. Stage 3 was run once.
- `few_vda_shell` and `few_vda_floor` (not public) were skipped. The held-out jobs were not opened.


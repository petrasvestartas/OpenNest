# Handover: coarse first steps in OpenNestCollision

Temporary folder. Remove it before this branch is merged.

## Goal
`NP_EXPL_STEP0` (research switch of Collision, off) lets the strip shrink in coarse steps first: 2 %, halved at every failure down to the normal 0.1 %.
An old log (E12) showed +1.38 points at about equal processor time with short budgets, +0.05 with medium ones. Is it a gain today? If yes: a rule in the
engine without a switch, in simple code. If no: the switch goes.

## Rule, fixed before any result
Adopted for a number of iterations (500, 1000, 2000, 4000 = default) if, on the jobs of stage 3:
- mean paired gain at least +0.3 points and its 95 % interval above 0 (bootstrap over jobs, seeds averaged),
- processor time at most +5 %,
- no job with more sheets, or more parts left out, in the median of its seeds; all layouts valid.

Limits of work only, no clock. One thread per solve. Three seeds. The held-out jobs (`held`, `few_held`) are not used; `one.py` refuses them.
`RULES.txt` is the text as first written.

## What is known
- One strip pass at the default gets 4000 x 0.65 / 3 = 867 iterations: near the "short budget" of the old log (650).
- The switch acts in every pass. From the second pass on the search starts from the best layout, and a cut of 2 % mostly fails there. So there are two
  kinds of variants: `S0.02` in all passes, `F0.02` only in a pass that starts without a layout (`cold_only.diff`, for measuring only).
- `*0.8` after the step gives the variant 0.8 of the iterations, to bring the processor time back to that of base.
- Pilot, stopped early: seed 1, 1000 iterations, 17 of the 33 jobs, `pilot_1000.jsonl`. Only times and validity were looked at, not the density:

| 17 jobs, 1000 iterations | base | S0.02 | F0.02 |
|---|---|---|---|
| processor time | 49.3 s | 58.2 s (1.18) | 62.3 s (1.26) |
| without the exact-fit search | 45.1 s | 53.3 s (1.18) | 56.7 s (1.26) |

  All 51 layouts valid. That F takes longer than S was not expected and is not explained. Measured on a busy computer, one run each.
  The 4000 iterations of the pilot were not reached.

## Plan
1. Build: `bash cloud/build.sh` (needs cmake, g++, patch, Python 3 with shapely and numpy; downloads the public jobs).
2. Pilot for the factor: times only, seed 1. Choose for each variant and number of iterations the largest factor in steps of 0.05 with time at most
   +5 %, before its density is looked at.
3. Stage 1, choice on the development jobs: steps 0.01, 0.02, 0.04, kinds S and F, with their factors. Per number of iterations the best mean gain
   among those within the time limit.
4. Stage 2: the chosen variant through the whole `on_nest_solve` (mode W) on the development jobs. There OpenNest2 searches after Collision,
   so the gain may be smaller; that is what users get.
5. Stage 3, once: the 44 new jobs, modes E and W. Decide by the rule. blaz1, fu, jakobs1 and jakobs2 were in the old log: give the result without them too.
6. If adopted: the rule in `exploration_phase` / `run_strip`, without `NP_EXPL_STEP0`, with a test, one line in the changelog and the README of the engine;
   same layouts as the measured variant; full test `python tools/run_tests.py --full`. If not: remove the switch and its lines in the README.

## Commands
Results go to `cloud/`, a stopped run continues where it was. Last number: processes. Do not run other work beside it, the times count.

```
bash cloud/build.sh
python cloud/run.py pilot.jsonl  dev+few 1     500,1000,2000,4000 E base,S0.02,F0.02,S0.01,F0.01,S0.04,F0.04 2
python cloud/run.py stage1.jsonl dev+few 1,2,3 500,1000,2000,4000 E 'base,S0.02*0.8,F0.02*0.8' 2
python cloud/run.py stage2.jsonl dev+few 1,2,3 4000 W 'base,F0.02*0.8' 2
python cloud/run.py stage3.jsonl new     1,2,3 4000 E 'base,F0.02*0.8' 2
python cloud/evaluate.py cloud/stage1.jsonl
```
The factors 0.8 are examples, not results.

## Files
`one.py` one solve, `run.py` many (job sets `dev`, `few`, `new`), `evaluate.py` the paired table, `new_jobs.py` and `fetch_new.py` the 44 new jobs (checked:
a fresh download gives the same files), `build.sh`, `cold_only.diff`.

## Rules of the repository
Commit subjects end with `[skip ci]`; plain text, only the owner as author. No private data: the repository is public.

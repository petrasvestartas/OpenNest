# Handover: one sheet fewer, all parts at once

Temporary folder. Remove it before the merge. **Done: the results are in RESULT.md**; the text below is the state before, with the old paths.

## Goal
After the search over sheet groups the poorest sheet is dropped and Collision moves all parts on the other sheets at once
(`src/opennest_core/pack_together.cpp`). Again while it succeeds. The old layout stays unless the new one is complete, valid by
the exact check and on fewer sheets. The same seed gives the same layout: the step ends by work, not by the clock.

## The rule for the work of one try
Needed fill = area of the parts / area of the sheets that remain.

| Needed fill | Work | A failed try takes (processor time, estimated from the rate below) |
|---|---|---|
| up to 70 % | 6e8 | 12 to 20 s |
| above 70 % | 1e8 | 2 to 10 s |

Set from nine jobs with three seeds, before any of the 18 new jobs was run:
- 10 of 12 successful tries needed at most 6.6e7 work; the two late ones 3.7e8 and 5.7e8, both on the same job at 69 % fill.
- All failed tries needed 73 to 85 % fill. One job succeeded at 84 %, so the step is not skipped by fill.
- 6e8 work took 12 to 60 s.
- Weak point: the long limit rests on one job.

**The limits are not to be changed after the 18 new jobs were run.** Those jobs only confirm or refute the rule.

## Results so far
- 14 jobs, 3 seeds, one limit of 2.5e8: 285 sheets before the step, 275 after it, no run worse, every layout complete and valid. 363 s
  for the step, 533 s for the search before it.
- Repair "solves take turns" (06aa1ae3) is merged; the step uses the same queue.

## State of the code
Untested, the last commit is WIP: the long function of `pack_together.cpp` is split into small ones, and the rule is in. It compiles
without warnings. `two_solves_test.py` has a new case (many short Constructive solves during one search over sheet groups), and
`pack_together_test.py` was adapted to the queue; neither has been run in that form.

## Open, in this order
1. **Bit comparison** of the split code with the version before (commit 0a369c44, limit 2.5e8 everywhere). Two of five jobs were the same
   when the run was stopped. Same `layout` in both outputs:
   `git worktree add ../before 0a369c44 && cp -r cloud ../before/ && bash ../before/cloud/build.sh before`, `bash cloud/build.sh same 2.5e8 2.5e8`, then
   `python cloud/run_jobs.py ../before/cloud/out/before few_strips_curved,few_cut_10_holes,few_strips_straight 1` and the same with `cloud/out/same`.
2. **Tests** with `bash cloud/build.sh now`, L = `cloud/out/now`:
   `python src/opennest_core/tests/pack_together_test.py L/nfp_nest.so L/nest_constructive.so L/nest_physics.so`,
   `python src/opennest_core/tests/two_solves_test.py L/nfp_nest.so L/nest_constructive.so L/nest_physics.so`,
   then `python tools/run_tests.py` and `python tools/api_test/api_test.py`.
3. **18 new jobs once** (generator seeds 201 to 218): `python cloud/run_jobs.py cloud/out/now new 1`. For comparison with the long limit
   everywhere: `bash cloud/build.sh long 6e8 6e8`, `python cloud/run_jobs.py cloud/out/long new 1`. Report what the rule gives away.
4. Random jobs through the step, 0 faults expected (rotation limits, sheet holes, slanted and unequal sheets, spacing, parts left out).
5. Typed time: compare with 2.111 at equal processor time, after the change of Constructive's time (`constructive-time`) is on main.
6. Measure whether part of the work of the group search can go to this step.
7. Then: skip hopeless searches, if a cheap and simple sign is found.
8. Texts: `reserved` of `on_groups_settings` and `fewer_sheets` in `on_core_capi.h` still name about ten seconds and 30 to 90 seconds;
   CHANGELOG entry; source list of compas_nest and the web build need `pack_together.cpp`. Core version 24 may collide with another branch.

## Rules
- One thread for measurements, processor time, not clock time. Python needs shapely.
- No co-author lines, `[skip ci]` at the end of the subject, no push without being asked.
- The held-out jobs (`few_held` and the held-out set of the quality gate) stay closed.

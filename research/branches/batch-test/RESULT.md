finished

# Times

One machine, 4 cores, `--full --jobs 2`, seconds after the build. "Before" is eba71f86. My own measurements ran beside the "before" run,
so its times are somewhat too high (the batch test most); the "after" run had the machine for itself.

| Test | before | after, all parts added | longest part |
|---|---|---|---|
| full test | 2460 (51 passed) | 984 (73 passed: the same tests, some in parts) | |
| batches on their sheets | 2013 | 442 | 114 |
| whole solve | 365 | 234 | 89 |
| C# API | 220 | 136 | not split |
| two solves at once | 200 | 237 | 66 |
| plug-in, older callers and files | 168 | 162 | not split |
| round sheets | 99 | 75 | 23 |
| tidy layouts | 97 | 100 | 54 |
| input order, strict | 94 | 94 | 29 |
| offcuts | 75 | 32 | not split |
| same seed, same layout | 66 | 73 | 21 |

0 failed and 0 not run in both. All rows: before.txt, after.txt. Quick set after: 586 s, 73 passed (quick.txt); it was not measured before.
Two solves, tidy, same seed and strict order do no less work: they only run side by side, which helps with --jobs.

# Batch test

- Full, before and after: 712 cases, compared one by one (solver, batches, sheets, rows, margin and spacing, attempts, seed, fewer_sheets,
  order). All four margins, with the improvement of whole layouts on for all of them. Same checks.
- Smaller per case: 2 copies of a part instead of 3 on smaller sheets, one construction instead of 3, 2 generations of 2 layouts instead of 3
  of 10, and 300 moves in the layout search of Constructive instead of 100 per part (1600 in a batch). 300 still change most layouts.
  With several batches each one still needs two or more sheets, except in some jobs of Collision (7 sheets for 4 batches), as before.
- On d14f120a (before 4004398e) the original fails on 14 rows; the new full test fails on the same 14 and on one more (Constructive, 2 batches,
  sheets of different size, strict order). On eba71f86 all 712 cases pass.
- Quick: same cases as before, but the layout improvement only at margin 10. On d14f120a the original quick set fails on 4 rows, the new one on
  the same 4 and one more.
- The margin fault shows only when attempts run side by side: with NFP_THREADS=1 neither version sees it. run_tests.py sets 2.

# Other tests

- `--part 2/4` (src/opennest_core/tests/shares.py): a test does every fourth piece. The rows of all parts together were compared with those of
  the version before: whole solve, tidy, two solves, input order strict, offcuts and round sheets have the same rows, none missing.
  For same seed only that all five pieces ran and passed.
- whole solve: "at most two sheets" and four rows with edge angles get a time limit of 5 s. Before, a search without any chance used up all of
  its work, about 15 to 30 s each. Same checks.
- offcuts: Constructive gets 0.5 s for a job instead of 1.5 s. C# tests: fewer rounds, restarts, generations and seconds, same jobs.
- Found on the way, fault of a test, not of the engine: solve_test.py left its own callback in the engine after typed_time, and a later solve
  with Constructive crashed. It puts the real function back now.

# Not done, not tested

- `--jobs 4` was not timed. `run_tests.py --base` was not run as a whole; its strict order comparison alone was, and passed.
- same_layout_test.py --compas was not run (compas_nest is not installed here). Windows and macOS were not tested.
- C# API and plug-in are not split: their commands share build folders. They are now the longest single tests.
- For the smaller jobs outside the batch test it was not checked that they still fail on older faults.

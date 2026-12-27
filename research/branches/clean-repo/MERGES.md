# Handover of the merges

State 27 December, main `8557e6c`. This session has nothing half merged and pushes nothing more to main. COORDINATION.md on `work/report` is up to date with
what it did; below is what is not in it.

## fabrication, rows-collision, collision-rounds: nothing tested here, only trial merges with main 8557e6c

| Branch | Conflicts |
|---|---|
| fabrication | nest_options.md, opennest2.md, opennest_collision.md, opennest_constructive.md, nest_solve.cpp, on_core_capi.cpp, wasm.sh. It contains timber-plates. Its core version is 26, main has 24 |
| rows-collision | CHANGELOG.md, nest_solve.cpp, solve_test.py |
| collision-first-steps | CHANGELOG.md |
| collision-rounds | tried before one-sheet-less and lsheets were in main: CHANGELOG.md, near_fit_test.py |
| one-sheet-less-2 | the owner has not decided; suggested after lsheets, both lengthen the same search |

## What to watch

- `lsheets` in main is commit 84c6b37 of the branch. Later commits are not in main.
- `solve_once` is split in main. Changes of a branch to the old function belong in `solve_with_nfp`, `solve_batch` and `regroup_batch` of nest_solve.cpp, those to
  `np_nest_multi` in `solver/job/search_legs.hpp`. Taking the branch's side of these files brings the old code back.
- `python cloud/lost_lines.py BRANCH MAIN [BASE] [-v]` lists what a branch changed since BASE and main does not have. BASE: the newest main the branch contains.
  Lines put elsewhere by hand are listed too, look at each one.
- compas_nest with `compas_nest_paths.patch` builds against 8557e6c; 136 tests pass, `test_layouts.py` was not run on it.
- Not tested for main 8557e6c: Windows, Mac, Rhino.

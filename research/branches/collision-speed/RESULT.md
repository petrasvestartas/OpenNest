finished

# OpenNestCollision: same layouts in less time

**21 % less processor time on five public jobs with the default 4000 iterations, on today's main (f987c889). All layouts are the same, bit for bit.**

## On the new main, old and new in turn, best of two, seconds of the engine without the exact-fit search

| job | before | after | ratio |
|---|---|---|---|
| swim | 8.08 | 6.77 | 0.84 |
| gardeyn9 | 19.97 | 12.82 | 0.64 |
| bins_trousers | 16.39 | 15.20 | 0.93 |
| three_sheet_sizes | 58.31 | 42.48 | 0.73 |
| hides1 | 62.55 | 52.49 | 0.84 |
| geometric mean | | | **0.79** |

75 jobs with 1000 iterations: 75 of 75 layouts the same, 12 % less time in all.
- `python3 tools/run_tests.py --full`: 84 of 85 passed. `plug-in, older callers and files` failed: its second half, `gh2_test`, stops at a version conflict of NuGet
  (RhinoCommon 8 and 9) before a test starts, as with the untouched old base. **gh2_test therefore did not run.**
- 0 warnings with GCC 13 and Clang 18 (`-O3 -Wall -Wextra`).

**Everything below was measured before main was merged, on 3b6695cb.** Main had only formatted the two changed files anew and shortened their comments.

## The three steps

| commit | step | engine time |
|---|---|---|
| 304f8524 | the edges of a part lie in flat arrays, once per pose; those beside an obstacle are left out four at a time | -7.8 % |
| 20d859f0 | what the tests need of an obstacle is kept until it moves; the sum over the small circles runs four at a time | -7.3 % |
| 1fb2fdf7 | with three or more certain collisions the quadtree only tells the order; the search ends with the last one | -5.5 % |

Steps 1 and 2 were measured with 1000 iterations on the two largest jobs and 4000 on the others, step 3 with 4000 on all. Step 3 is the narrowest: with 1000
iterations on the two largest it was 4.2 %, below the limit of 5 %; with 4000, the default, 7.0 and 5.5 % in two series.

## Old and new in turn, best of three, seconds of the engine without the exact-fit search

| job | before | after | ratio |
|---|---|---|---|
| swim | 2.48 | 2.18 | 0.88 |
| gardeyn9 | 6.05 | 4.47 | 0.74 |
| bins_trousers | 15.29 | 13.89 | 0.91 |
| three_sheet_sizes | 51.11 | 36.89 | 0.72 |
| hides1 | 56.05 | 49.27 | 0.88 |
| geometric mean | | | **0.82** |

One thread, three runs side by side on four cores. The machine is shared and its speed drifted by up to about 15 % during the day; therefore only runs
in turn are compared. `python3 cloud/compare_speed.py OLD NEW` repeats the table.

## Why it ends here
The next steps are below 5 %. Tried and not kept: boxes of the obstacles four at a time 1.6 %, points transformed two at a time 0.5 %, fewer edges for the quadtree
0.6 %, a tighter bound for deep overlaps nothing. What is left is spread out (`cloud/speed_notes.md`, meant for the notes on the branch `research`).

## Tested
- Same layouts as the base: 75 jobs with 500, 1000 and 2000 iterations, 225 of 225; the five jobs with 4000; Fit 1, 2, 3 and three starts on three jobs, 12 of 12
  with one thread. With three threads the same as with one, except Fit 3 on two jobs: there the number of threads sets the number of searches, and
  the base gives the same layouts as the new engine with three threads.
- `np_speed_equiv_test` compares every pose with the plain quadtree search. It now also moves the parts in between. Two defects put in on purpose, an outline
  that is not renewed and a search that ends one collision early, are found. It also passes with Clang and the plain version of the four-at-a-time code.
- 0 warnings with GCC 13 and Clang 18 (`-O3 -Wall -Wextra`); the commit with the repairs is the same as in `work/collision-first-steps`.
- `python3 tools/run_tests.py --full`: 50 of 51 passed. `plug-in, older callers and files` failed: its first half passes, its second, `gh2_test`, stops at a
  version conflict of NuGet (RhinoCommon 8 and 9) before a test starts, with the untouched base too. **gh2_test therefore did not run.**

## Not tested
Windows, macOS, ARM, Rhino and Grasshopper; `np_nest_multi`, warm starts and priorities on their own; the gain with several threads; the held-out jobs were not opened.
The WebAssembly build of the documentation was not made again.

## Recommendation
Merge without `cloud/`. It merges with `work/collision-first-steps` with a conflict in `cloud/RESULT.md` only.

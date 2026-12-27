finished

# One sheet fewer, all parts at once: confirmation

**In short.** The step holds on everything it was tested with: 5 of 114 sheets saved on 18 jobs nothing was tuned on, nothing worse, and the fixed
work limits give nothing away. At equal typed time it is never behind main or 2.111.0.0. One fault was found and repaired (section 3).

**Recommendation: merge** `work/one-sheet-less`, without the folder `cloud/`. The work limits stay as they are.
The second idea (search up to 18 parts per sheet, one constant) meets its rule too; it is on `work/one-sheet-less-2` with
`cloud/SECOND_IDEA.md`, and wants a decision of its own because it costs about 25 seconds more on such jobs.

Pushing to `work/one-sheet-less` was allowed. Raw rows: `cloud/results/`. Main is merged in up to 8516e25b.

## 1. The split code packs as before
| Compared at a limit of 2.5e8 | Runs | Same layout | Runs in which the step changed the layout |
|---|---|---|---|
| public few-parts jobs, seeds 1 and 2 | 14 | 14 | 2 |
| random jobs, seeds 301 to 350: plain, holed, slanted, unequal and too few sheets, 4 rotation limits | 50 | 50 | 35 |

No layout of the 50 random jobs has a fault, more sheets or more parts left out than before the step.
`pack_together_test.py` and `two_solves_test.py` pass.

## 2. The 18 new jobs (generator seeds 201 to 218), one run each, limits unchanged
| | Sheets | Step, processor time |
|---|---|---|
| main (without the step) | 114 | - |
| this branch, 1e8 / 6e8 | 109 | 110 s |
| long limit 6e8 everywhere | 109 | 431 s |

5 jobs save a sheet, none is worse, all 18 layouts are complete and valid. The long limit gives the same layout on all 18.
The rule for the work holds: it gives nothing away here and takes a quarter of the time.
All five gains came at a needed fill of 63 to 68 %, so under the long limit; the tries above 70 % (74 to 93 %) all failed, and failed
with 6e8 too.

Only as a check of the reason, not to change it: with 1e8 everywhere three of these five gains are gone (seeds 208, 209, 214).
The long limit for loose sheets is needed.

## 3. Found while reading: jobs in metres with round corners
Collision's tolerances are meant for millimetres, and `frame_keepouts` leaves out pieces below 1e-4 square units. The step handed over the
drawing as it was. On a sheet 1.0 x 0.7 (metres) with corners of radius 0.06 the parts then lay in the corners, the exact check refused the
layout, and the step never saved a sheet. Now it nests such a job larger, as every other solve does (`unit_scale.h`).
Two jobs: 7 -> 7 sheets before, 7 -> 6 after. In millimetres all 64 layouts of section 1 stay the same bit for bit.
`pack_together_test.py` has the case.

## 4. Tests
On the code with main de331cb1 merged in and section 3 included:

`tools/run_tests.py --full`: 52 passed, 0 failed, 0 not run (with .NET SDK 9.0.321, shapely, numpy, rhino3dm), 3187 s after the build.
Two other runs used the computer at that time. "batches on their sheets" took 2597 s of it.
After that run one function changed once more (the exact check without its unused branch for mirrored copies). On that last version the 64 layouts of
section 1 are again the same bit for bit, `pack_together_test.py` (37 checks) and `two_solves_test.py` (61) pass.

## 5. Against 2.111.0.0 and main at equal typed time
7 public few-parts jobs (the two of the source `wood` are skipped), seeds 1 to 3, 21 runs a cell, one thread, processor time.
Settings of the Grasshopper components. Sheets in total, in brackets the processor time of all 21 runs:

| Solver, time | 2.111.0.0 | main | this branch | known best |
|---|---|---|---|---|
| Constructive, 10 s | 146 (228 s), 18 parts left out | 118 (173 s) | 118 (174 s) | 111 |
| Constructive, 30 s | 141 (671 s) | 117 (438 s) | 116 (452 s) | 111 |
| Constructive, 60 s | 139 (1303 s) | 117 (737 s) | 114 (721 s) | 111 |
| OpenNest2, 60 s | 153 (353 s) | 117 (303 s) | 114 (359 s) | 111 |
| Collision, 60 s | 161 (879 s) | 117 (807 s) | 117 (838 s) | 111 |

- No job and seed needs more sheets than with main; every layout is valid; only 2.111 leaves parts out. Against 2.111 no run is worse either.
- All gains over main are on `few_strips_curved` (7 -> 6), the only job of the seven where main is above its known best by two sheets.
  At 10 s the step has no time left, with Collision neither: its first solve alone takes the time given on that job.
- 2.111 has no time limit for OpenNest2 and Collision. They got as many generations or rounds as take the processor time this branch used
  on the job, but do not hit it exactly: the ends are 4 s instead of 11 and 53 s instead of 34.
- A first run of this comparison was thrown away: my script left `rotations` at the default of the C interface (steps of 90 degrees), not at that of the
  components.

## 6. With the moved sources of main (6028cc4d)
Main moved and reformatted all sources and brought new behaviour for parts in holes. The step moved along; `pack_together.*` has the new style.
- The 18 new jobs once more: all 18 layouts the same bit for bit as in section 2.
- `pack_together_test.py` (37 checks), `timber_plates_test.py` (20) and `two_solves_test.py` (61) pass.
- `tools/run_tests.py --full`: 55 passed, 0 failed, 0 not run.
- Then main up to 8516e25b came in (tests in parts, examples; no engine). The full set once more on that last state: **77 passed, 0 failed,
  0 not run**, 832 s with `--jobs 4`.
- GCC 13 and Clang 18 build the four 2D projects with 0 warnings.

## 7. Which jobs still need more sheets than known, and why
Of 25 public few-parts jobs 17 reach their known best. 8 need one sheet more:
- `few_strips_curved`, new jobs 202, 203, 208, 209, 214, 215: curved strips, needed fill 74 to 82 %. The step gets them to one sheet above it. For the last one a try of six
  times the work found nothing either (6 new jobs). The known layouts have the strips of one curvature side by side; my guess is that the search does not
  find that order. Not looked into.
- 213: 13.1 parts per sheet's worth of area, and the search only starts up to 13. This is the second idea.

## 8. Not done, not tested
- The web build (`tools/web/wasm.sh` names the new file, Emscripten is not here), Windows, macOS, Rhino and Grasshopper themselves.
- The two jobs of the source `wood` and all held-out jobs: not opened.
- The new jobs with other solver seeds than 1, and with Collision or Constructive as the first solver.
- Time of the step: usually 5 to 20 s, but the work does not count the points of the sheet outline. One job on sheets with round corners of 64 points took 53 s.
- `compas_nest` needs `pack_together.cpp` in its source list. Core version 24: check that no other branch uses that number.
- The lead of `cloud/TIMBER_PLATES.md` (small slots cost sheets) was added while this ran; not followed.
- The engines were compared at typed times (section 5) before main moved the sources; section 1 likewise.

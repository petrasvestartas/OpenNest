finished

# Split of the long functions

Branch `work/split-collision`, made from `work/readable` (e5b2be84); pushing it was allowed. Main has taken `work/readable`, the moved
source folders and the change of holes in the meantime, so main (62a53ab1) is merged into this branch: 15a8da12. It also merges into the main of 27 December (bb264f70) without a conflict.

`np_nest_units` (about 720 lines) and `solve` of the constructive engine (about 470) are gone. `nest_physics_capi.cpp` went from 2083 to
119 lines, `constructive/engine.cpp` from 1039 to 154. No function of `src/cpp/nfp` (without its bench) and `src/cpp/core` is longer than 85 lines now.
Exported functions, structs and environment switches are the same.

## How it was checked

`cloud/layouts.py` solves a fixed set of jobs with two builds (work counted, not timed) and compares every result bit for bit, also what is
printed and the verdict: straight and slanted parts, all fit modes, holes, several and holed sheets, spacing, order, priorities, warm
starts, metres, switches.

| Step | Commits | Proof |
| --- | --- | --- |
| Collision: passes, input and output, switches, parts and sheets, solve, warm start and many sheets | 66742be1 0cadecf0 4a0fb08e cb00904a 4cc549c4 786754ea 5155ab7b f5137966 | after every commit 115, later 139 jobs identical and 3 jobs of the test build; CPU 148 s against 139 to 151 s. `np_poll_layout`: 20000 random states, none differs |
| Constructive: `solve` and what it calls | e48df8d1 71921a41 | 65 of 65 jobs identical, twice; its 5 tests pass; CPU 145.7 s against 142 to 145 s |
| NFP: stages, engine, search, no-fit polygons | 1c5fa6b3 d43ca9c9 286e4016 | 148 of 148 jobs identical (101 of the engine, 47 whole jobs); `nfp_tests` pass; the jobs reach 96 to 100 % of the lines of the stages |
| NFP: fit angles, convex pieces, jostle, best layout | bdd5f7c3 | 148 of 148; 60000 random outlines and 4000 pairs of part and sheet identical; 101 jobs with the two jostle switches on identical |
| Core: readers of plates and bodies, drawings, free rectangle | d4867078 136c105a acdc39e2 a03f4386 | 828 runs of plates, 2024 of drawings, 1500 random rectangles: none differs |
| Core: one solve of a job; pair block, cut lines, features of a plate | 596e3caa b9a699ea | 148 of 148 jobs; 828 runs of plates, 700 of cut lines, 500 of pair blocks: none differs |
| Merge of main | 15a8da12 a5464901 | see below |

Moving and changing are in separate commits, with one exception: `bdd5f7c3` and `b9a699ea` split functions where they stand.

## The merged state against main (62a53ab1)

| What | Result |
| --- | --- |
| Collision, 151 jobs (12 new ones with rings in rings, four of which depend on main's new rule for holes) | 151 identical; CPU 154.8 and 155.6 s |
| NFP, Constructive, whole jobs, 196 jobs | 196 identical; CPU 210.6 and 206.0 s. The one trace of `NC_TRACE` that differs prints times |
| `tools/run_tests.py --full --base origin/main` | 54 passed, 1 failed, 0 not run (3083 s). The one, "geometry of the plug-in", needs the .NET 8 runtime and only 9.0 is here; run on 9.0 (`DOTNET_ROLL_FORWARD=Major`) it passes. The run was started on 15a8da12; the four collision tests and the 151 jobs were repeated on a5464901, which only renames two variables |
| GCC and Clang, `-Wall -Wextra` | Collision, Constructive, NFP and the command-line program build, no warning that main does not have; the program 17 in place of 19 with GCC, Collision with its bench 48 in place of 52. The 3D engine is unchanged |
| Exported C functions | the same names in all three libraries as main |

Conflicts solved by hand: `fill_cavities` has main's rule (a part with others in its holes stays, its holes move with it) in
`passes/fill_cavities.hpp`; the rest were paths and names of texts.

## Not tested

- Windows, macOS and arm64. On arm64 a compiler may join a multiplication and an addition differently after a split, so the last bits of a layout could change there.
- The WebAssembly build: no Emscripten here. All changed sources and the four files of `tools/web` pass GCC's syntax check with `OPENNEST_WEB` and a stub of
  `emscripten.h`. `docs/javascripts/wasm` was not built again.
- The plug-ins inside Rhino; C# was not changed. Jobs with a time limit differ from run to run on one build, so they are only covered by the tests.
- `np_bench` and the command-line program of Collision do not compile with Clang 18 (structured bindings captured in OpenMP, `solver/driver.hpp`). `work/readable`
  has the same error; not changed. With GCC they build.

## What compas_nest needs

Nothing for this split: only headers and `.inc` files are new, no `.cpp` file, and its package takes whole folders. Main's move of the
source folders does need new paths in its `CMakeLists.txt`.

## What differs besides the layout

- After a refused `np_nest_warm_one` the live preview is closed; before, it stayed marked as active.
- A dead block of `NFP_DEBUG` and one count printed by `NFP_DUMP_PAIR` are gone, `NFP_PROFILE` prints one line per generation instead of two.

## Seen, not changed

- NFP: a missing or zero `part_quantities` counts as one copy in the plain search, but the tidy, blocks and exact-fit stages read it without a check.

## Other branches

Their changes to code that has moved belong here:

| Branch | Change | Now in |
| --- | --- | --- |
| automatic | `iter_mode` 2 in `np_nest_units` | `collision/solver/job/switches.hpp`, where `g_iter_mode` is set |
| collision-first-steps, fill-holes | holes move with their part | already in main and here |
| one-sheet-less, one-sheet-less-2 | flag 8: no lines printed by `np_nest_multi` | `collision/solver/job/search_legs.hpp` |
| constructive-limit, lsheets, rows-collision | `NestJob::solve_once` | `core/nest_solve.cpp`: `solve_with_nfp`, `solve_batch` and `regroup_batch` |

## Next step

Long functions that are left, all outside this task: `gf_chain` (349 lines, `collision/solver/group_fill.hpp`), `Geometry::positions` (281) and the
constructor of `Impl` (170) in `constructive/geometry.cpp`, `partition` (242) and `mutate` (158) in `constructive/include/layout_search.hpp`,
`compact_left` (165, `collision/solver/driver.hpp`), and the `main` functions of the benches.

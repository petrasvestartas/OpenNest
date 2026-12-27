finished

# Clean repository: result

**The move and the clean-ups are in main (62a53ab), without `cloud/`.** `CLEANUP.md` has the inventory and the reasons. Delete `cloud/` when the other branches are merged: they need `move_sources.py`.

## Still to take

`git merge work/clean-repo` without `cloud/`, on top of main bb264f7, which is contained:

1. **Unused files deleted:** `icons/` (12 MB of drawings; the website has its own copies in docs/assets/icons), `src/api/console`, `tools/bench3dm/tidy_bench.py`
   and `opennest_job_io.py`. All stay in the history of git.
   Also 63 pictures in docs/ that no page shows (5.2 MB): a link to one of them from outside breaks with the next publication of the website.
2. **Comments:** 845 lines less in 71 files. They say what holds and why, no longer how it came about. Notices of ports, sources and licences are as before.
   No line of code changed; the machine code of all solvers and C++ tests is byte for byte the same.
3. **Python of tools/ and the tests:** 122 files formatted after ruff.toml, functions instead of named lambdas, words instead of one-letter names. Findings of
   `ruff check`: 845 before, 28 now, all long texts. The quick test set passes on this state (74 of 74), before the last merge also `geometry of the plug-in` and the MCP server.

4. `release.py preflight` no longer stops at a difference that is not text.

Points 2 and 3 leave out every file that a waiting branch changes, so they give those branches no conflict. When the branches are merged, the same is still
to do for these files: 166 of the 580 source files, among them `nest_physics_capi.cpp`, `driver.hpp`, `nest_geo.cs` and `on_core_capi.h`.

## The other branches

In a worktree of the branch. f8df118 is the last main before the move, 0c485ea is "Paths to the moved sources" on main:

```bash
git show origin/work/clean-repo:cloud/move_sources.py > /tmp/move_sources.py
git merge f8df118                                    # conflicts here are the branch's own work, still in the old folders
python /tmp/move_sources.py . --commit               # two commits: files moved, paths corrected
git merge -s ours 0c485ea                            # both sides are now the same move of the same main; right only here
git -c merge.directoryRenames=true merge origin/main
python /tmp/move_sources.py .                        # must say 0 files moved; lists old names that are left
```

A direct merge of main gives needless conflicts. Then `git clean -ndX src` shows built files left in old folders.

Tried with each branch in a clone, state of 27 December. No file stays in an old folder, and the move itself gives no conflict.

| Branch | Conflicts with f8df118, its own | Conflicts with the clean-ups | What to do there |
|---|---|---|---|
| automatic, constructive-limit, one-sheet-less, one-sheet-less-2, window-and-esc | - | - | nothing |
| batch-test | tidy_test.py | - | - |
| collision-first-steps | CHANGELOG.md | - | - |
| lsheets | nfp_geometry.inc | - | - |
| rows-collision | CHANGELOG.md, drawing.cpp | - | - |
| hides5 | CHANGELOG.md, NestingContext.cpp, NestingEngine.cpp, place_parts.inc, nfp_tests.cpp | tools/bench3dm/README.md | keep the short readme; the new sentence ("That is no time limit ..") goes to research/solvers/measuring.md, "Budget" |
| timber-plates | - | tools/check_docs.py | keep the imports from `tools/docs`; add `from pack_examples import DATA` and the branch's line with `DATA.get`; the message names `tools/docs/pack_examples.py` |
| fabrication | - | DEVELOPING.md, tools/check_docs.py | check_docs as above; keep the short DEVELOPING.md, `run_tests.py --list` shows the single tests |
| split-collision | nest_physics_capi.cpp | engine.cpp, DEVELOPING.md, readmes of collision and constructive | engine.cpp: the branch's side, main changed only a comment there. DEVELOPING.md: links to research/solvers as in main, the file names of the branch. Readmes as in main, the branch's new texts go to research/solvers/collision.md and constructive.md |
| collision-rounds, fill-holes, readable, uv-atlas | | | in main |

Branches with a `cloud/` of their own: delete it before the merge.

## Numbers, without cloud/

| | main before (de331cb) | now |
|---|---|---|
| entries in src | 13 | 3: `cpp`, `api`, README.md |
| entries in tools | 31 | 13 |
| tracked files | 1511 | 1487 |
| longest readme for building | 392 lines | 40 lines |
| DEVELOPING.md | 371 lines | 229 lines, 59 of them the new source map and style of `readable` |
| folders of src/api and src/cpp without a readme | core, C# classes, both Grasshopper plug-ins | none, apart from `api/cpp` (one header) |

The long readmes are word for word in `research/solvers`. The size goes from 55 to 38 MB; 29 MB of it is the website.
The readme of the MCP server has 71 lines: it is its page on PyPI.

## Found and repaired

- The move broke the C++ tests of `nfp`: the parts of the C interface compiled alone did not find Clipper2. Repaired in `move_sources.py`.
- `move_sources.py` changed itself when `cloud/` was tracked, and left `cd mcp` in the readme of the server. Repaired.
- `tools/nest_geo_harness` no longer compiled, on main too, because no script ran it. One source file was missing in its project. All its checks pass;
  it is now in `run_tests.py --full`.
- Paths of one computer in the C# console, in opennest_2.csproj and in the command-line program of Collision. Removed.
- Comments in the C++ and the source map in DEVELOPING.md named the long readmes. They name `research/solvers` now.

## Tested (Linux, 4 cores, GCC 13, Clang 18, .NET SDK 9)

Commit c47d72e against main before the move (f8df118). Main 62a53ab differs from it only in comments, the words of four links, how the command-line program of Collision prints its usage, and the double line in the geometry test:

| What | Result |
|---|---|
| Machine code of nfp_nest, nest_physics, nest_constructive, nest_spectral | byte for byte the same, so the layouts are too |
| `run_tests.py --full --base f8df118` | 55 passed, 0 failed, 0 not run, with the layouts of the NFP and 3D solvers against the base |
| Grasshopper 1 and 2, Rhino command, opennest_net | build; the same resources, types and methods |
| check_docs, `mkdocs build --strict`, `release.py preflight` | pass |

On the same clean-ups over the older main (de331cb):

| What | Result |
|---|---|
| `run_tests.py --full --base` | 54 passed, 0 failed, 0 not run; the same list of tests as main, and one more |
| C++ with GCC and with Clang, each solver and its tests | builds. Clang 0 warnings, GCC 1, gone in main since |
| File lists of all C# projects | the same as main |
| pytest of the MCP server | 131 passed, 2 skipped (protoc, session_py) |
| Example programs, `run_examples` | pass |
| Static command-line program from `src/cpp` alone, as in the Dockerfile | builds and solves the example |
| Ten branches after the recipe | all solvers compile |
| compas_nest with the patch, 465 tests | all pass or are skipped as before, but one, see next section |

## Not tested, or open

- Windows and Mac, no workflow was started. Nothing was opened in Rhino.
- `docker build` itself: no Docker here, only the same build by hand. The WebAssembly build: no Emscripten here.
- The branches after the recipe with the present main: merged, not compiled again. Their tests were not run.
- compas_nest with the patch and main 62a53ab: builds, its 136 tests without `test_layouts.py` pass; the layouts were tested on the older main only.
- compas_nest: `test_options_are_in_step_with_opennest` fails with 7 differences, and with the unmoved main the same 7. compas_nest is still the one of 2.111.
  `test_layout_does_not_disappear_when_the_engine_ends[opennest_constructive]` passes but took several minutes; with the unmoved main it had not ended
  after 2 minutes either.
- `bake_engraving_font.py` with the fonts of today does not give the committed `engraving_font.inc`, on main too. Do not run it before you know which is right.

## compas_nest

`compas_nest_paths.patch`, for main 0573613: `git apply compas_nest_paths.patch`, in the same commit as the new `external/nest`. Its source package has the
same files under new paths, and `core/README.md`. `tools/api_test` keeps its place, because a test of compas_nest calls it.

## When the other branches are merged

`python cloud/format_tools.py . ruff` (Ruff 0.17.8) formats the Python files that are left. Then run all tests.

## You decide

| Question | Recommendation |
|---|---|
| `src/cpp/nfp/out/` (results of a benchmark), named only in RESEARCH_NOTES.md | move to research/ together with the notes |
| `src/cpp/nfp/RESEARCH_NOTES.md`, 556 lines | keep; move to research/solvers/nfp_notes.md, C++ comments name it |
| research/EXPERIMENT_LOG_COLLISION.md, ALGORITHM_COMPARISON.md, 3D_NESTING_RESEARCH.md, speed/, nestfab_public/STUDY.md | keep: the only record of what was tried and why |
| research/API_CONSISTENCY.md | keep, a test writes and compares it |
| research/cpp_backend/AUDIT.md | keep or delete: the work it plans is done, names old folders |
| research/nest_physics/ | keep; `ENGINE_DIR` in research_loop.py needs the new folder, it does not start now |
| research/forum/ (plan and report on forum posts) | not about the solvers: delete, or keep privately |
| AGENTS.md, "Prioritize the native C++ solver and the complete five-sheet benchmark ..." | delete, an old task |
| grasshopper_plugin/ holds the manifests of all Rhino packages | rename, in a change of its own with publish.yml |
| Downloads of the examples that people already have fetch `main` and look in the old folders | accept; a new download works |

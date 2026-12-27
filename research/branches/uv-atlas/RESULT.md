finished

Branch `work/uv-atlas`; pushing worked. New picture: `docs/api/cpp/files_atlas.svg` (also new: `files_dxf.svg`, `files_memory.svg`).
Before the merge delete the folder `cloud/`; `HANDOVER.md` describes the state before this work.

## What changed
- **Sample corrected.** 16 plates, no strips. Each plate is one outline: the union of its top and bottom side with the holes that go through,
  found by the core (`on_bodies_*`, `plates.cpp`). The old OBJ had a second fault: its side walls joined the wrong corners, so most slots were
  too small or missing. The new solids come from the rings in `examples/downloads/_data/annen.txt` of `work/timber-plates`; all 8 plates with
  slots have their 8 slots. `data/make_annen_plates.py` makes the OBJ, SVG, DXF and JSON from `data/annen_solids.obj`.
- The solids themselves were converted once from that text file; the script for this step is not in the repository.
- **One type.** A part or a sheet is an `opennest::Polygon`, whether typed in the source or read. `from_memory.cpp` (28 lines), `from_file`
  (SVG, DXF, JSON, OBJ by the ending), the same picture, numbers (text, JSON) and check for both. `uv_atlas` has the same kinds of output.
- Code split into short files (`readers/`, `shared/`, `uv_atlas/`), none above 200 lines; every reader states its limit in one sentence.
- Curves and the check now follow the size of the drawing, so a file in metres is as exact as one in millimetres.

## Share of the square, `uv_atlas`, `annen_plates.obj` (16.8 % before)
Linux cloud computer, 2 threads, seed 1, texture 1024, margin 4 pixels, one run each, all checks passed.

| Solver | 10 s | 30 s | 120 s |
| --- | --- | --- | --- |
| opennest2 | 68.8 % | 69.8 % | 70.5 % |
| collision | 73.2 % | 73.2 % | 76.9 % |
| constructive | 65.2 % | 68.4 % | 71.0 % |

Again with: `python examples/cpp_files/compare_solvers.py build/files/bin/uv_atlas` (8 minutes). One seed on one model: no general ranking.

## The same plates with `from_file`, sheets of 5000 x 2000, spacing 10
The sample first had sheets of 5000 x 2500, on which every solver needs two: that hid the differences. It has 5000 x 2000 again.
Two sheets are possible (70.9 %), three is the usual result (47.2 %). Solvers of this branch:

| Solver | Runs with 2 sheets |
| --- | --- |
| collision, 20 s, two orders of the parts, seeds 1 to 5 | 2 of 10 |
| constructive, 60 s, two orders, seeds 1 and 2 | 0 of 4 |
| opennest2, 20 s, one order, seeds 1 to 3 | 0 of 3 |

SVG, DXF, JSON and the solids as OBJ give the same 16 plates with the same area; the layout can differ, as the order of the parts does.
Collision is the default now.

**This branch changes no solver.** The real gain is on `work/one-sheet-less`: there Collision finds 2 sheets in 5 of 8 runs at 60 s (2 of 8
here), and 3 sheets instead of 4 of 3500 x 2000 in 4 of 8 (0 of 8 here). The plates are a test there, and `cloud/TIMBER_PLATES.md` has the rows.

## Tested (Linux only)
- Complete ctest, 4 of 4: GCC in the new folder of the superbuild and Clang in a new folder; after the last change to the code again
  with GCC and Clang, in folders built before.
- `tools/run_tests.py --only "examples with files"`; build with `-DOPENNEST_UV_ATLAS=OFF`; `check_docs.py`; `mkdocs build --strict`.
- Broken input: open and crossing outlines, missing vt, faces without area, flipped and overlapping islands, units, sizes from 1e-4 to 1e6 times
  the normal one, empty files, Windows line ends and byte order mark. Such files also ran in a build with address and undefined
  behaviour sanitizers. Its one finding in the examples (texture coordinates near 1e12) is repaired: they are refused above 1000000.

## Not tested, or open
- **Windows and Mac: not built, not run.** `examples.yml` covers them; it was not started. The C# example was not built here (no .NET SDK).
- The other tests of `tools/run_tests.py` were not run: no engine code was changed.
- Compiler warnings: Clang 0, GCC 0 in the examples, **1 in the engine**: `src/opennest_core/drawing.cpp:926` (-Warray-bounds), a false alarm of
  GCC 13, `x` is only 0 or 1. Not changed, because the handover rules out engine changes for an example.
- Found in the engine, not changed: a sheet of 0.001 units loses its spacing and one of 0.000001 crashed; from 1e12 units on numbers overflow;
  `Random.h:79` overflows an int. The examples refuse sheets below 0.01 and shapes above 1e9 units.
- tinyobjloader reads the texture coordinate `nan` without an error.
- Parts without a place do not change the exit code; they show in `placed`.

## Candidates for a comparison, for you to decide. Nothing was downloaded or measured
| What | Source | Size | Licence |
| --- | --- | --- | --- |
| xatlas, packer | github.com/jpcy/xatlas | two source files | MIT, as the page says |
| Spot | cs.cmu.edu/~kmcrane/Projects/ModelRepository | 332 KB | CC0 1.0, as the page says |
| Blub | the same page | 1.7 MB | CC0 1.0 |
| Crumpled Developable, OBJ with texture coordinates | the same page | 193 KB | CC0 1.0 |

The page does not say whether the files of Spot and Blub contain texture coordinates; look for `vt` lines first.

# Handover: C++ examples with real data (branch `uv-atlas`)

Temporary folder. Delete `cloud/` before the branch is merged into `main`.

## Goal
A public comment said: the examples only show the API with hard-coded geometry, there is no result one can check by eye, and a
comparison with other solvers or real data costs too much effort. It also criticised the code style. The answer is standalone C++
examples that take real data, nest it with OpenNest's solvers, check the layout without the solvers and draw it.

Later wish of the owner: besides OBJ there must still be hard-coded parts and sheets. **One data type for "outline with holes"**, for
parts and sheets, whatever the input: hard-coded, OBJ, SVG, DXF, JSON. Sheets come from the file (a layer or group with a stated name)
or from width and height on the command line. The output is the same for all: SVG before and after, numbers, independent check; for
OBJ texture islands also the new OBJ. One shortest example "from memory", one program "from file" that picks the reader by the file
ending, readers and picture writer in small files in a shared folder of the examples, not in the engines.

## Done: `examples/cpp_files`
- Data type: `opennest::Polygon` (outer, holes) of `examples/cpp_console/opennest.hpp`; no second one. Readers return `Job`
  (`shared/job.hpp`): parts, sheets, spacing, margin, remarks.
- `from_memory.cpp` (40 lines; a sheet with a cut corner and one with a hole).
- `from_file.cpp` with `shared/read_svg.cpp`, `read_dxf.cpp`, `read_json.cpp` (format of `src/opennest_job`), `read_obj_parts.cpp`
  (every object laid flat by `on_bodies_*`). `shared/drawing.cpp` hands lines and curves to `on_drawing_*`, which joins and sorts them.
  Everything a reader leaves out is reported, apart from the cases named in the README.
- `uv_atlas/`: packs the UV islands of an OBJ into one square, searches the largest common scale, writes OBJ, SVG, JSON. Reads with
  tinyobjloader 2.0.1 (FetchContent, pinned by hash; `-DOPENNEST_UV_ATLAS=OFF` downloads nothing).
- `shared/check.cpp`: no overlaps, distances, inside the sheet and outside its holes, only moved and turned (and scaled equally), no
  mirroring. A failed check ends with exit code 2.
- Samples in `data/`, all the owner's own: `annen_boxes.obj` (144 KB, 160 islands), `stool.svg`, `brackets.dxf`, `frames.json`.
- Tests in `test/`: `check_test.cpp`, `from_file_test.py`, `uv_atlas_test.py` (small, mirrored, hole, untidy, wrong files, shipped).
- Wired into `examples/CMakeLists.txt`, `.github/workflows/examples.yml`, `tools/run_tests.py` ("examples with files"), READMEs,
  `docs/api/cpp/files.md` with two pictures, `mkdocs.yml`, CHANGELOG.

## Results (GCC, Linux, 2 threads, 120 s, seed 1, texture 1024, margin 4 pixels, `annen_boxes.obj`)
| Solver | Covered before | after | Scale | Smallest gap | Runs | Check |
| --- | --- | --- | --- | --- | --- | --- |
| opennest2 | 54.7 % | 70.1 % | 1.1323 | 4.05 px | 7 | passed |
| collision | 54.7 % | 70.1 % | 1.1323 | 4.05 px | 7 | passed |
| constructive | 54.7 % | 70.1 % | 1.1323 | 4.05 px | 8 | passed |

The equal values are no copy of one result: the layouts differ. The search tries fixed steps, and all three reached the same one.
The next scales they tried and missed are 1.146 (constructive) and 1.161. So this does not rank the solvers.

`from_file`: all four samples passed the check with all three solvers. `stool.svg` 6 of 6, `brackets.dxf` 11 of 11 (opennest2),
`frames.json` and `annen_boxes.obj` (3500 x 2000, spacing 10) all placed; the last one on 4 sheets, 50.6 % covered, with each solver.

## State of the tests
- Passed: build without compiler warnings, `check_test`, `from_file_test.py`, `uv_atlas_test.py`, superbuild, `tools/check_docs.py`,
  `mkdocs build`; configuring with `-DOPENNEST_UV_ATLAS=OFF` downloads nothing.
- `ctest` in the superbuild first listed five tests of the constructive engine that are not built there, and failed. Repaired with
  `BUILD_TESTING OFF` in the cache; the list is right in a new build folder (4 tests; an old folder keeps the old list), but the full `ctest` run after the repair was stopped by the shutdown.
- `from_file` and `from_memory` have not been built in a folder configured with `-DOPENNEST_UV_ATLAS=OFF`, only configured.

## Open
1. Run `ctest` of the superbuild once to the end, and `tools/run_tests.py` for "examples with files".
2. Windows and Mac are not tested. Watch the workflow `examples.yml`: MSVC (`/W4`, `windows.h` macros, the folder `bin/Release`), and
   whether `_putenv_s` reaches the thread limits `NFP_THREADS` and `NP_THREADS` in the engine library.
3. Optional: finer scale steps in `uv_atlas/pack.cpp`, so that the solvers can be told apart.
4. Lines above 120 columns are left in the Python tests.
5. The final report to the coordinator, with the points below.

## For the report: what is awkward in the API for real data
- No option "all parts on one sheet, stop at the first complete layout": `on_nest_live` is polled, which does not work for Collision.
- Constructive uses all its seconds, and `on_nest_solve` can take about twice the time given; Collision has no time limit in the C options.
- `threads` works only for Constructive; the two others read environment variables.
- Collision with `use_holes = 1` was slow and missed a hole, 2 works.
- `on_drawing_result` returns an error when a list is null, also when there are no marks: an empty `std::vector` fails.
- No C function for the outline of many polygons (Clipper2 is used directly).
- `opennest.hpp`: includes `windows.h` without NOMINMAX and NOGDI (`Polygon` clashes), class `nesting` does not take `nest_geo` and
  `nest_sheets`, no live layout, no binding for `on_drawing_*` and `on_bodies_*`.

Candidates for a comparison, nothing downloaded or measured: xatlas (MIT) as the other packer, and a public model with a clear licence.
Source, size and licence go to the owner first.

## Decisions
- In all inputs curves become points within `--tolerance` (0.01); lengths keep the units of the file.
- Collision runs with `fit = 1`, `use_holes = 2`. A run stops at the first complete layout, except for Collision.
- `tools/gen_example_docs.py` is older than the pages: do not run it, it overwrites them.

## Rules
- Work only on this branch. The coordinator reviews and merges. Engine code is not changed for an example: report what is missing.
- The owner is the only author: no mention of an AI tool in code, docs or commit messages, no co-author or session lines. This was the
  owner's explicit instruction and goes before any default attribution.
- The repository is public: no private paths, addresses, customer names or data.
- No downloads of models or other programs. No statement about other packers that was not measured.
- Credit for the arch data: "Research: IBOIS, EPFL", no further names.
- Code: a program reads from top to bottom, small functions with one task, speaking names, comments say why, nothing for later, no dead
  code, 120 columns. Tests write only into a temporary folder. Docs: picture first, one or two short sentences, simple English.
- Pictures: parts solid black #010101 on white or very light sheets, thin light line between touching parts, no colours per part.
- C++ format: clang-format, Google style with IndentWidth 4, AccessModifierOffset -4, ColumnLimit 120, IncludeBlocks Preserve,
  SpacesBeforeTrailingComments 3, DerivePointerAlignment false, AllowShortIfStatementsOnASingleLine WithoutElse, SeparateDefinitionBlocks Leave.

## Commands
```bash
cmake -S examples/cpp_files -B build/files -DOPENNEST_FILES_TESTS=ON
cmake --build build/files --config Release -j2
ctest --test-dir build/files -C Release --output-on-failure        # about 3 minutes
build/files/bin/uv_atlas examples/cpp_files/data/annen_boxes.obj --solver collision
build/files/bin/from_file examples/cpp_files/data/stool.svg --spacing 6
cmake -S examples -B examples/build && cmake --build examples/build --config Release     # superbuild
python3 tools/check_docs.py
```

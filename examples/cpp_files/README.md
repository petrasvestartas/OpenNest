# From points or a file to a checked layout

Four programs. `from_memory`, `from_file` and `uv_atlas` use OpenNest's solvers, and a part or a sheet is always the same type: `Polygon`, an outline with holes.

| Program | Input |
| --- | --- |
| `from_memory` | Points in the source, the shortest start: [`from_memory.cpp`](from_memory.cpp) |
| `from_file` | An SVG, DXF, JSON or OBJ file. The ending of the file picks the reader: [`from_file.cpp`](from_file.cpp) |
| `pack_3d` | Solids of an STL file (text), packed into one box by OpenNest3D: [`pack_3d.cpp`](pack_3d.cpp) |
| `uv_atlas` | The UV islands of an OBJ file, packed into one square texture as large as possible: [`uv_atlas/`](uv_atlas) |

```bash
cmake -S examples/cpp_files -B build/files          # Windows: add -A x64
cmake --build build/files --config Release
build/files/bin/from_memory
build/files/bin/from_file examples/cpp_files/data/annen_plates.svg --spacing 10
build/files/bin/from_file examples/cpp_files/data/annen_solids.obj --width 5000 --height 2000 --spacing 10
build/files/bin/uv_atlas examples/cpp_files/data/annen_plates.obj
build/files/bin/pack_3d examples/cpp_files/data/blocks.stl 100 100 70 2              # box, spacing
build/files/bin/pack_3d examples/cpp_files/data/machine_parts.stl 180 180 180 0 36   # and cells along the box
```

On Windows the programs are in `build\files\bin\Release`. You need CMake 3.20 and a C++20 compiler. `uv_atlas` downloads one
header, [tinyobjloader](https://github.com/tinyobjloader/tinyobjloader) (MIT); `-DOPENNEST_UV_ATLAS=OFF` leaves this program out.

`pack_3d` writes an STL file; GitHub and most viewers show it as a model that turns. It checks that every part is in the box, not the distances.
The others write a picture with before and after, print the numbers and write them as JSON; `uv_atlas` also writes the
OBJ file with new texture coordinates. The exit code is 0 when the layout passed the check, 1 for input that cannot be used,
2 when the layout did not pass. Started without a file, `from_file` and `uv_atlas` show their options.

## The pictures of the first page

From the folder `examples/cpp_files/data`:

```bash
bin=../../../build/files/bin          # Windows: ../../../build/files/bin/Release, in Git Bash
$bin/from_file cardboard_shell.svg  --solver opennest2    --width 1700 --height 1000 --spacing 5
$bin/from_file steel_parts.svg      --solver opennest2    --width 1200 --height 900  --spacing 4 --seconds 40
$bin/from_file strips.svg           --solver collision    --poles 16 --iterations 10000 --seed 100
$bin/from_file gaskets.svg          --solver collision    --width 1000 --height 700  --spacing 3 --seconds 40
$bin/from_file reciprocal_shell.svg --solver constructive --width 1200 --height 600  --spacing 3
$bin/from_file kitchen.svg          --solver constructive --width 2800 --height 2070 --spacing 4 --margin 10 --rotations 4
$bin/pack_3d machine_parts.stl 180 180 180 0 36
$bin/pack_3d blocks.stl 100 100 70 2
```

The strips are the hard one. The picture shows all 48 on one sheet, from a run of 19 minutes with the same solver; the command above took 9 minutes and placed 46.

## What `from_file` reads

| File | Parts | Sheets | Limit |
| --- | --- | --- | --- |
| [`.svg`](readers/read_svg.cpp) | path, polygon, polyline, line, rect, circle, ellipse, with transforms | the shapes in the group (or layer) `sheet` | Texts, pictures, `<use>` and round corners of a `<rect>` are left out and reported; styles, also hidden shapes, are not looked at |
| [`.dxf`](readers/read_dxf.cpp) | LINE, ARC, CIRCLE, ELLIPSE, LWPOLYLINE, POLYLINE | the shapes on the layer `sheet` | Splines, blocks, hatches and texts are left out and reported; binary files cannot be read |
| [`.json`](readers/read_json.cpp) | jobs of [`opennest_job`](../../src/cpp/command_line): `parts`, `spacing`, `margin` | `sheets` | How to solve is not read, the options of this program count |
| [`.obj`](readers/read_obj.cpp) | every object (`o`, or `g` without any `o`) laid flat | none | Faces have three or four corners; an object without a flat side is left out and reported |

- `--width` and `--height` replace the sheets of the file, as many as needed.
- A solid plate becomes the union of its two sides, with the holes that go through. So it also fits when its edges are slanted.
- In drawings OpenNest joins lines to outlines and finds the holes. Open lines and outlines that cross themselves are left out and reported.
- Lengths keep the units of the file. A sheet has to be at least 0.01 units wide, and no shape larger than 1e9.
- Curves become points. `--tolerance` is the largest distance between them, a 100000th of the drawing when it is not given.

## The numbers

For a comparison give the other program the same file, sheet or texture size, distances, time and threads.

| Number | Meaning |
| --- | --- |
| `parts`, `placed`, `sheets_used` | Parts with their copies, those that found a place, sheets with at least one part |
| `covered` | Area of the placed parts without their holes, divided by the area of the used sheets without theirs |
| `covered_before`, `covered_after` | Share of the square from 0 to 1 that the islands cover. Places covered twice count once |
| `scale` | Length in the new texture divided by the length in the old one, the same for all islands. Larger is better |
| `spacing`, `margin` | Smallest allowed distance between parts, and to the edge of the sheet. In pixels for `uv_atlas`, where both are `margin` |
| `smallest_gap` | The distance measured in the result, `null` when it is far more than asked for |
| `seconds`, `threads`, `seed`, `runs` | Time of the search, threads allowed to the solver, first seed, solver runs |

## The three solvers

**`from_file`**, the 16 plates on sheets of 5000 x 2000, 10 mm apart. Two sheets are enough (70.9 % covered), but no solver finds that every
time. The result depends on the seed and on the order of the parts, so try several `--seed` when a sheet matters.

| Solver | Runs that needed 2 sheets | The others |
| --- | --- | --- |
| collision, 20 s | 2 of 10 | 3 sheets, 47.2 % |
| constructive, 60 s | 0 of 4 | 3 sheets, 47.2 % |
| opennest2, 20 s | 0 of 3 | 3 sheets, 47.2 % |

**`uv_atlas`**

Share of the square that the 16 plates cover, 16.8 % before. One run each with 2 threads, seed 1, a texture of 1024 pixels and
4 pixels between islands, on a cloud computer with Linux. The search ends by the clock, so other computers give other numbers.

| Solver | 10 s | 30 s | 120 s |
| --- | --- | --- | --- |
| opennest2 | 68.8 % | 69.8 % | 70.5 % |
| collision | 73.2 % | 73.2 % | 76.9 % |
| constructive | 65.2 % | 68.4 % | 71.0 % |

```bash
python examples/cpp_files/compare_solvers.py build/files/bin/uv_atlas               # Windows: build/files/bin/Release/uv_atlas.exe
```

`uv_atlas` starts at the scale at which the islands cover half of the square. When all fit it goes on 10 % larger, when they do
not it halves the step. Steps below 0.2 % are not worth a run: it starts again from the best layout with the next seed.

## The check

[`shared/check.cpp`](shared/check.cpp) does not use the solvers. Parts do not overlap, the distances hold, everything is inside the
sheet and outside its holes, and every part was only moved and turned, for `uv_atlas` also scaled by the common factor. `uv_atlas`
reads its written file again for this and allows 0.01 pixels; the other two allow a millionth of the size of the sheets.
Rotation limits are not checked.

## Limits of `uv_atlas`

- All islands go into one square, also those of several materials.
- Islands that lay on each other to share a texture get their own places.
- A third texture coordinate is not kept, and none may be farther than 1000000 from 0.

## The files

`stool.svg`, `brackets.dxf`, `frames.json`, `kitchen.svg`, `steel_parts.svg`, `gaskets.svg` and `machine_parts.stl` were drawn for this example. In the kitchen, the steel parts and the gaskets small parts fit into the openings of large ones. `tangram.svg` and `boxes.svg` are puzzles: the parts fill the sheets when the layout is right. `blocks.stl` has 20 solids for
`pack_3d`. `strips.svg` is a set of 48 curved strips of the CG:SHOP 2024 packing competition, the example of the Shadoks team. `cardboard_shell.svg`
and `reciprocal_shell.svg` are plates of built structures and studies. The others are 16 plates of a timber arch: as solids in
`annen_solids.obj`, and as outlines in `annen_plates.obj`, `.svg`, `.dxf` and `.json`. The plates have slanted edges, so each outline
is the union of the two sides. [`make_annen_plates.py`](data/make_annen_plates.py) makes the outlines from the solids with OpenNest's
core. Research: IBOIS, EPFL.

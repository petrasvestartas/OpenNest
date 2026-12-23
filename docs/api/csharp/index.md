# C# Examples

Four native engines, called through P/Invoke.

| Engine | What it does | Examples |
| --- | --- | --- |
| `nfp_nest` | 2D, no-fit polygon + genetic algorithm, with a rectangle fast path | 02, 03, 04, 08, 12, 13 |
| `nest_physics` | 2D, collision / overlap relaxation | 01, 05, 09 |
| `nest_constructive` | 2D, constructive search on identical rectangular sheets | 10 |
| `nest_spectral` | 3D, triangle meshes into a box | 11 |

06 and 07 are plain grid layouts and call no solver.

You give part and sheet polygons. You get back, per part, *rotate by an angle*, *move by (tx, ty)* and
*which sheet*. The angle is in **degrees** for `nfp_nest` and in **radians** for `np_nest` and `nc_solve`;
sheet id `-1` means the part did not fit.

The native libraries are found by bare name, so each `.dll`/`.dylib`/`.so` must sit next to the executable.

Each example below is a self-contained project — download it, run `run.bat` (Windows) or
`run.command` (macOS, Linux); the first build compiles the engine it uses from source. Every function and
parameter is listed in the [C API reference](../reference.md).

| # | Example |
| --- | --- |
| 01 | [Collision](01_collision.md) — Nest parts (one with a hole) into a sheet (with a hole) with the physics (collision) engine |
| 02 | [NFP + GA](02_nfp.md) — Nest parts into a sheet with the NFP + genetic-algorithm engine (handles concave parts + holes) |
| 03 | [Live animation (NFP)](03_live.md) — Run the NFP engine on a background thread and poll the evolving best layout (progress, fitness, live poses) |
| 04 | [Clearance offset](04_offset.md) — Grow every part and shrink the sheet by a clearance with nfp_offset_polygon, then nest the offset geometry |
| 05 | [Attributes](05_attributes.md) — Carry a point (a part's centroid) and read it at the placed pose: attributes move with the part |
| 06 | [Pack (array)](06_pack_array.md) — Lay parts out in a deterministic grid: a fixed number of columns per row (no nesting) |
| 07 | [Pack (distance)](07_pack_distance.md) — Lay parts out in a grid, wrapping to a new row once a row reaches a maximum width |
| 08 | [Text (font)](08_text.md) — Render a label to single-stroke engraving polylines using the bundled OpenNest VDA font |
| 09 | [Multi-sheet](09_multi_sheet.md) — Spread more parts than one sheet holds over several sheets with the physics engine, compare the four `fit_mode` values and read the quality verdict |
| 10 | [Constructive](10_constructive.md) — Nest onto identical rectangular sheets with the constructive engine: only the angles you list, a keep-out and optional mirroring. The run stops at a time limit |
| 11 | [3D nesting](11_nest_3d.md) — Pack triangle meshes into a box with the 3D engine `nest_spectral` (voxel grid, 24 orientations, clearance) |
| 12 | [Rotation limits and fixed order](12_rotation_and_order.md) — Give every part its own rotation limit, then nest the same parts twice with `nfp_nest_ex`: in the order the solver prefers and in the order you supply |
| 13 | [Zero distance and common cut lines](13_cut_lines.md) — Nest parts without a gap, then turn them into cutting lines with `on_cut_lines`: a line that two parts share is cut only once, and nothing is cut on the edge of the sheet |

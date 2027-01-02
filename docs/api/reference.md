# C API reference

The functions of the four engines. The headers in the source have every detail.

| Library | Header | Used by |
| --- | --- | --- |
| `nfp_nest` | [`nfp_nest_capi.h`](https://github.com/petrasvestartas/OpenNest/blob/main/src/cpp/nfp/capi/nfp_nest_capi.h) | OpenNest1, OpenNest2 |
| `nest_physics` | [`nest_physics_capi.h`](https://github.com/petrasvestartas/OpenNest/blob/main/src/cpp/collision/nest_physics_capi.h) | OpenNestCollision, `opennest_job` |
| `nest_constructive` | [`nest_constructive.h`](https://github.com/petrasvestartas/OpenNest/blob/main/src/cpp/constructive/include/nest_constructive.h) | OpenNestConstructive |
| `nest_spectral` | [`nest_spectral_capi.h`](https://github.com/petrasvestartas/OpenNest/blob/main/src/cpp/packing_3d/nest_spectral_capi.h) | OpenNest3D |

## Rules for all engines

- Polygons are flat arrays: `x0, y0, x1, y1, ...` for all parts in a row, plus an array with the vertex count of each.
- You allocate the output arrays: one entry per part copy.
- To place a part, rotate it about the origin, then move it by `(tx, ty)`. The result is measured from the lower left
  corner of the sheet's bounding box.
- Sheet id `-1` means not placed.
- For a gap between parts, grow the parts and shrink the sheet with `nfp_offset_polygon` first
  ([example 04](https://github.com/petrasvestartas/OpenNest/blob/main/examples/downloads/cpp/04_offset/main.cpp)). `nfp_nest` can also do it itself; the `spacing` field of `NpParams` has no effect.
- Set a parameter struct to zero before you fill it in, so that fields added later get their default.

| | Angle | Copies |
| --- | --- | --- |
| `nfp_nest` | degrees | quantity array |
| `np_nest` | radians | repeat the outline for every copy |
| `nc_solve` | radians | quantity array |
| `nest_spectral` | 3 x 3 matrix | quantity array |

## nfp_nest

| Function | What it does | Example |
| --- | --- | --- |
| `nfp_nest` | Nest with no-fit polygons and a genetic algorithm. Returns the number of placed parts, below 0 on error. | [02](https://github.com/petrasvestartas/OpenNest/blob/main/examples/downloads/cpp/02_nfp/main.cpp) |
| `nfp_nest_ex` | `nfp_nest` with one more argument, `NfpOptions`. Set `structSize` to the size of the struct. `inputOrder` 1 (loose) places the parts in the order you pass them, 2 (strict) also never goes back to an earlier sheet, `skipHoles` 1 leaves the holes of parts empty. See [Input order](../components/sheets_and_clearance.md#input-order). | none |
| `nfp_pack` | Lay parts out in a grid, without nesting | [06](https://github.com/petrasvestartas/OpenNest/blob/main/examples/downloads/cpp/06_pack_array/main.cpp), [07](https://github.com/petrasvestartas/OpenNest/blob/main/examples/downloads/cpp/07_pack_distance/main.cpp) |
| `nfp_offset_polygon` | Grow or shrink one polygon | [04](https://github.com/petrasvestartas/OpenNest/blob/main/examples/downloads/cpp/04_offset/main.cpp) |
| `nfp_text_to_polylines` | Text as single-line strokes for engraving | [08](https://github.com/petrasvestartas/OpenNest/blob/main/examples/downloads/cpp/08_text/main.cpp) |
| `on_cut_lines` | Turn placed outlines that touch into cutting lines, every shared line once. Declared in [`on_core_capi.h`](https://github.com/petrasvestartas/OpenNest/blob/main/src/cpp/core/on_core_capi.h). See [Cut Lines](../components/cut_lines.md). | [13](https://github.com/petrasvestartas/OpenNest/blob/main/examples/downloads/cpp/13_cut_lines/main.cpp) |
| `on_kerf_lines` | The path of the tool for placed outlines: half the kerf outside the parts and inside their holes. In `on_nest_solve` it is the field `kerf`, and `on_nest_cuts` gives the path. See [Kerf](../components/sheets_and_clearance.md#kerf). |
| `on_check_run` | What would go wrong when a nest is cut: `on_check_create`, sheets, parts and places, `on_check_run`, then one `on_finding` for each fault, with its place and a sentence. See [Check](../components/check.md). |
| `on_nest_part_grain`, `on_nest_sheet_grain` | The grain of a part and of a sheet of a job, in degrees. See [Grain](../components/sheets_and_clearance.md#grain). |
| `on_place_labels` | Find the place, size and direction of a name or number on every part. `on_move_label` moves it with the part, `on_labels_beside` finds places next to parts without room. Declared in [`on_core_capi.h`](https://github.com/petrasvestartas/OpenNest/blob/main/src/cpp/core/on_core_capi.h). See [Label](../components/label.md). | |
| `on_nest_report` | Numbers about a finished layout: area used, parts, cut length, starts and the largest empty rectangle per sheet. `on_report_text` writes them as text or CSV, `on_sheets_of_rings` sorts loose outlines into sheets with holes. |
| `on_sheet_rest` | What is left of every sheet behind one straight cut, as an outline for the next job. |
| `on_plates_create` | Flat plates out of solids: thickness, outline with holes, equal plates, groups of one thickness and the move from the model to the sheet. `on_plates_counts`, `on_plates_solids` and `on_plates_parts` read the result, `on_plates_destroy` frees it. |
| `on_tool_path_create` | The path of a leaning tool along the slanted edges of a plate, and the outline to nest so that it has room. `on_tool_path_error` first, then `on_tool_path_counts`, `on_tool_path_moves` and `on_tool_path_room`; `on_tool_path_destroy` frees it. From C++: `tool_path`; from C#: `ToolPath`. | [18](cpp/18_fabrication.md) |
| `on_polygons_read` | Outlines with holes out of an OBJ, PLY or JSON file. `on_polygons_error` first, then `on_polygons_counts`, `on_polygons_get` and `on_polygons_name` read the result, `on_polygons_destroy` frees it. From C++: `read_polygons`; from C#: `Polygon.Read`. |
| `on_unroll_create` | Lays surfaces flat: NURBS surfaces with trim loops, flat faces, joints between faces, and curves and points that go along. `on_unroll_counts`, `on_unroll_faces`, `on_unroll_parts` and `on_unroll_carried` read the result, `on_unroll_destroy` frees it. From C#: the class `Unroll`; from Python: `src/cpp/core/tests/unroll_io.py` shows every call. |
| `on_mesh_unroll_create` | Lays a mesh of polygons flat in pieces without overlaps: edges fold or are cut, or smooth pieces are flattened as a whole. Also even stripes through the mesh (`on_mesh_unroll_stripes` reads them), and flaps. In `mesh_unroll_capi.h`. `on_mesh_unroll_counts`, `on_mesh_unroll_pieces`, `on_mesh_unroll_lines`, `on_mesh_unroll_edges` and `on_mesh_unroll_mesh` read the result, `on_mesh_unroll_destroy` frees it. From C#: the class `MeshUnroll`; from Python: `src/cpp/core/tests/mesh_unroll_io.py` shows every call. |
| `nfp_poll_layout` | Best layout so far, while a solve runs on another thread | [03](cpp/03_live.md) |
| `nfp_progress`, `nfp_fitness` | Generation and fitness reached so far | [03](cpp/03_live.md) |
| `nfp_clock_ended` | 1 = the clock ended the last call before `workLimit` did: the same seed may give another layout |
| `nfp_cancel`, `nfp_cancel_reset` | Stop a running solve; clear the stop request before the next one | [03](cpp/03_live.md) |

Main fields of `NfpParams`:

| Field | Meaning |
| --- | --- |
| `placementType` | 0 box, 1 gravity, 2 squeeze, 3 bottom left |
| `rotations` | Angles per part (360/n degree steps) |
| `smartRotations` | 1 = also try angles that line up a part's longest edge. A limit per part (argument `part_rotations`) always wins. |
| `generations` | Generations of the genetic algorithm |
| `populationSize`, `mutationRate`, `seed` | Genetic algorithm settings. Seed -1 uses the time. |
| `timeBudgetSecs` | Above 0: stop after this time |
| `maxSheets` | 0 = all sheets you pass |
| `spacing`, `sheetSpacing` | Gap between parts, distance to the sheet edge. They are independent: with `sheetSpacing` 0 parts may touch the edge. |
| `tryAllRotations` | 1 = compare several angles, up to 12, at each placement |
| `exactNfp` | 1 = full resolution, slower |
| `mode` | 0 single thread, 1 default, 2 several seeds in parallel (`numSeeds`) |

Fields of `NfpOptions` (0 = off):

| Field | Meaning |
| --- | --- |
| `inputOrder` | 1 loose, 2 strict |
| `skipHoles` | 1 = the holes of parts stay empty |
| `tidy`, `blocks` | Loose parts are put where they touch most; equal parts are also tried in pairs |
| `exactFit` | 1 = also search for parts that fill a sheet exactly |
| `thinOutlines` | 1 = search with fewer points on circles and free curves |
| `workLimit` | More than 0 = `timeBudgetSecs` becomes a limit in steps of work, so that the same seed gives the same layout on every computer |
| `simplifiedSearch`, `extendedSearch` | For experiments |

## nest_physics

| Function | What it does | Example |
| --- | --- | --- |
| `np_nest` | Nest by collision and overlap relaxation. Returns 0 on success. | [01](https://github.com/petrasvestartas/OpenNest/blob/main/examples/downloads/cpp/01_collision/main.cpp), [09](https://github.com/petrasvestartas/OpenNest/blob/main/examples/downloads/cpp/09_multi_sheet/main.cpp) |
| `np_last_quality` | Checks the last layout: overlaps, unplaced parts, stopped early. Returns 1 if it is clean. **Always call it:** a layout can contain overlaps. | [09](https://github.com/petrasvestartas/OpenNest/blob/main/examples/downloads/cpp/09_multi_sheet/main.cpp) |
| `np_nest_prio` | `np_nest` with a list of parts that must be on the sheet. Only for `fit_mode` 1. | none |
| `np_last_prio` | How many of those parts are missing | none |
| `np_nest_warm_one` | Add parts to an existing layout on one sheet; the parts already there may move. Returns 1 if it did not work. | none |
| `np_poll_layout`, `np_progress` | Best layout and rounds so far, from another thread | none |
| `np_cancel`, `np_cancel_reset` | Stop a running solve; clear the stop request | none |

Main fields of `NpParams`:

| Field | Meaning |
| --- | --- |
| `fit_mode` | 0 fewest sheets, 1 one sheet, 2 global bin pack, 3 group & fill. See [Fit](../components/sheets_and_clearance.md#fit). |
| `iter_mode`, `iter_budget`, `time_budget_secs` | `iter_mode` 1: run `iter_budget` rounds. 0: run for `time_budget_secs`. |
| `max_sheets` | Most sheets to use. **0 means 6**, not "all". |
| `num_rotations` | Number of start angles; parts end at any angle. 1 = parts are not turned. |
| `n_starts`, `seed` | Number of seeds to run, first seed |
| `part_holes_mode` | 0 keep holes empty, 1 fill them after the nest, 2 fill them first |
| `pole_max` | Circles per part for collision tests, 0 = 48 |
| `final_compact` | 0 off, 1 slide down and left, 2 slide in several directions |
| `n_threads` | Threads for `fit_mode` 3, 0 = 4 |

## nest_constructive

| Function | What it does | Example |
| --- | --- | --- |
| `nc_solve` | Nest on identical rectangular sheets, with keep-outs. Returns 0 complete, 1 partial, below 0 error. | [10](https://github.com/petrasvestartas/OpenNest/blob/main/examples/downloads/cpp/10_constructive/main.cpp) |
| `nc_poll` | From another thread: the best layout of the running solve | |
| `nc_last_error` | Text of the last error on this thread | [10](https://github.com/petrasvestartas/OpenNest/blob/main/examples/downloads/cpp/10_constructive/main.cpp) |
| `nc_version` | Name and version | [10](https://github.com/petrasvestartas/OpenNest/blob/main/examples/downloads/cpp/10_constructive/main.cpp) |
| `nc_cancel` | Stop a running solve | none |

Set `struct_size` in `NcParams` and `NcStats` to the size of the struct. All other fields of `NcParams` need a valid
value too; example 10 shows a working set.

## nest_spectral

| Function | What it does | Example |
| --- | --- | --- |
| `nest_spectral` | Pack triangle meshes into one box. Returns the number of placed parts. | [11](cpp/11_nest_3d.md) |

| Field of `NsParams` | Meaning |
| --- | --- |
| `voxel_resolution` | Voxels along the longest side of the box, 0 = 64 |
| `num_orientations` | 1, 4, 6 or 24 right-angle orientations |
| `height_penalty` | How strongly parts are kept low, 0 = 1e8 |
| `clearance` | Smallest distance between parts and to the walls; 0 = parts may touch |
| `sort_by_volume` | 1 = largest part first |
| `threads` | Worker threads |

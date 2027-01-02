# Changelog

All notable changes to **OpenNest**, newest first. Version numbers match the Yak / Rhino Package
Manager releases (`https://yak.rhino3d.com/packages/opennest`) and the `v<version>` git tags /
GitHub Releases. Each entry describes what the release actually changed.

> Write what changes for users under `## [Unreleased]` at the top. The publish workflow turns that section into the
> entry of the new version and adds the commits since the previous tag.

## [Unreleased]
- New component **Unroll Mesh** (Grasshopper 1 and 2), also for C++ and C#: lays meshes with ngons flat in pieces without overlaps. It finds which
  edges fold and which are cut, keeps to a sheet size, a number of faces or a largest angle, numbers the sides that belong together, and takes curves and points on the mesh along. With
  `Flatten` smooth pieces are stretched flat as a whole (boundary first flattening), on request up to a largest stretch.
  `Shape` cuts straight strips, curved strips or blocks, or finds what needs the fewest sheets. Shape 5 cuts even stripes through the mesh, along tubes,
  round them, diagonally or along guide curves. `Flaps` adds flaps to glue or rivet, `Rivet Size` the holes for the rivets, in the flaps and where they will lie. Unroll is as before.
- OpenNestConstructive: much faster with outlines of many points, so more parts find a place in the same time.
- Example `uv_atlas`: a real model with 147 texture islands, and a comparison with xatlas and sparrow.
- Source code in shorter functions, same layouts.

## [2.113.0.0] - 2026-12-28
- OpenNestCollision: a sheet the search did without stays empty. Before, small parts were spread over it at the end. This saves
  sheets when their sizes differ.
- OpenNestCollision, Fit 3 (group & fill) with parts in holes: parts that are left over go into the holes of the placed ones.
- Cut Lines with a kerf no longer ends the program when outlines overlap.
- C++, C# and Python: the path of a leaning tool along slanted edges (`tool_path`, `ToolPath`) and the room it needs on the sheet. Example
  "Kerf and fabrication" with the timber plates of the Annen arch.

## [2.112.3.0] - 2026-12-28
- The live preview of OpenNest never shows parts of the nest before.

## [2.112.2.0] - 2026-12-27
- Example "From drawing to cutting" in C++, C# and Python: kerf, grain, the path of the tool and a check.
- Shorter documentation: 11 example pages for code instead of 41.
- The source code has one style. Layouts are the same as before.

### Commits
- Maintenance release (no functional changes).

## [2.112.1.0] - 2026-12-27
- OpenNestCollision: a single part as long as its sheet no longer stands out of it by up to 0.2 mm.

## [2.112.0.0] - 2026-12-27
**Fewer sheets**
- Jobs with few parts per sheet (up to about 13, equal sheets) need fewer sheets: after the solve all three solvers search which parts share a
  sheet and turn them edge against edge. It takes typically 30, at most about 90 seconds of one processor more; the option `Fewer Sheets` turns it off.
- After that search OpenNestCollision moves all parts at once onto one sheet fewer, typically ten seconds more. It saves sheets above all with long
  curved parts: 10 of 285 sheets on 14 test jobs with three seeds, 5 of 114 on 18 new ones, and none got worse.
- That step tries up to five times when the parts cover 70 to 80 % of the sheets it aims at. 16 timber plates reach the fewest sheets in 37 of 40
  solves instead of 20; other jobs of this kind take about 40 seconds of one processor more.
- L- and U-shaped sheets, sheets with holes and slanted offcuts: all three solvers find most layouts that fill them without waste. They now place parts
  exactly as wide as an arm of the sheet, and the search above also runs for a single sheet, and for up to 30 parts a sheet that leave no waste.
- OpenNest2 also places a part with an inner corner, such as an L, round the corner of a hole in the sheet. It never did, however much room there was.
- A part exactly as large as the sheet inside its margin is no longer left out with some sheet sizes, and none waits while a sheet is empty.
- OpenNest2 makes three searches from different orders of the parts and keeps the best layout, in Grasshopper and the Rhino command too. Jobs of
  more than 1000 parts have one.
- OpenNestCollision and OpenNestConstructive also try one sheet less when all parts are placed, and find exact rows and grids that they missed
  before. They leave fewer parts out, and more layouts end with a larger rest.

**Better packing**
- OpenNestCollision goes on when all parts fit on one sheet, until its rounds are used, and leaves a larger rest. Such jobs take about three times
  as long, seconds in most cases; other jobs take the same time.
- OpenNest2 with `Tidy` on also tries regular rows of equal parts, for six copies or more of a part that covers at least a quarter of a sheet.
  Such jobs take about twice, at most four times as long; not with a given order of parts.
- OpenNest2 lays parts that have other parts in their holes in rows and pairs too, and keeps such a layout when it saves height instead of length.
- OpenNestConstructive starts from regular rows too when a job has many equal parts, within the same time.
- OpenNestCollision also tries regular rows when a job has many equal parts, and keeps them when they leave a larger rest.
- Parts on open ground, round ones too, go into the holes of other parts where they fit, with `Tidy` on and all three solvers. What lies in a hole
  stays in holes, unless the layout gets shorter or a sheet is saved.
- OpenNestConstructive is faster, most of all with rings and other parts with holes drawn with many points. The same number of constructions gives
  the same layout.

**Prepare**
- New component Prepare (Grasshopper 1 and 2) and Rhino command OpenNestPrepare: solids, meshes, surfaces, blocks and drawings become flat nesting
  parts, with small gaps closed, double lines removed and marks where something needs a look.
- Pockets, blind holes, countersinks and steps become engravings. Slanted, chamfered and rounded edges do not: a message names the parts and the largest angle.
- In drawings the frame, title block, pointer lines and centre marks are left out; Keep Notes keeps them.

**New options**
- `Fewer Sheets` of OpenNest2, OpenNestCollision and OpenNestConstructive, on by default (`FewerSheets` in the Rhino command). It turns parts to any
  angle; `Rotations` 1, and the `Rotations` of Geometry, stay exact limits. Above 1 the `Rotations` of a Grasshopper solver is a hint, as before.
- `Any Sheet Order` of OpenNest2, off by default (`AnySheetOrder` in the Rhino command): the largest sheets first are tried as well.
- The live preview and `Progress` work for all three solvers in Grasshopper, the Rhino command, C#, C++ and Python.

**Ready for cutting**
- New option **Kerf** of OpenNest2, OpenNestCollision and OpenNestConstructive (Grasshopper 1 and 2, Rhino command, C#, C++, Python, MCP server): the full
  width of the cut. The parts keep room for it. 0, the default, changes nothing.
- Cut Lines has a last input **Kerf**: the lines become the tool path, so that parts get the size they were drawn with, also along shared cuts. The Rhino
  command draws and measures that path too.
- New inputs **Grain** and **Not Opposite** of the Geometry components and **Sheet Grain** of the Sheets components, `Grain` in the Rhino command: parts lie with their
  grain along that of the sheet.
- New component **Check** (Grasshopper 1 and 2): what would go wrong when a nest is cut, in plain words and with the place. The Rhino command prints the
  same after every nest. It was tested by simulation, not on a machine.
- New example Timber plates in C# and C++: plates with slanted edges are laid flat, nested, and put back into the arch.

**C++ examples with real data**
- `examples/cpp_files`: `from_memory` nests points in the source, `from_file` the shapes of SVG, DXF, JSON and OBJ files, `uv_atlas` packs the
  texture islands of an OBJ file into one square. All check the layout without the solvers and draw it.

**Changed defaults and times**
- OpenNestCollision needs about a sixth less time for the same layouts.
- `Seconds` 10 of OpenNestConstructive is the default, and the search for fewer sheets comes on top. Any other time holds for both, and
  the solver goes on with what the search leaves; below 5 seconds it gets all of it.
- After OpenNestCollision and OpenNestConstructive the search for exact rows takes a few seconds, up to about 23 on large jobs on a busy computer,
  and at most as long again as a time that is given.
- C# `Nesting` and C++ `nesting` turn parts to any angle by default (`Rotations` 0), before by quarter turns. Set 4 for the old behaviour, 2 for half turns only,
  or give the parts a grain.
- C# `Nesting` and C++ `nesting` keep a margin below half of the spacing, as everywhere else. Before, they raised it to that half.

**Repairs**
- OpenNestCollision with the same seed gives the same layout on a busy computer too, also when parts are left over.
- OpenNestConstructive with a fixed number of constructions gives the same layout for every number of threads; it can differ from the one of
  2.111. With a time limit the clock still decides how far it gets.
- OpenNest2 with a time limit, and the search after OpenNestCollision and OpenNestConstructive: a layout that the limit cut off no longer takes the
  place of a finished one. On jobs with large sheets parts were left out or a sheet more was used.
- OpenNestCollision fills the holes of a part that itself lies in a hole, such as a ring in a larger ring. Before, the parts for its hole went to
  the place where it had been.
- OpenNestCollision ends sooner after a stop.
- Rhino stays usable while solvers run in Grasshopper 1 and 2: ESC and `Run` off act at once. Before, the live preview could keep the window
  busy until the solve had ended.
- The layout always comes out after ESC in Grasshopper 1. Before, a solver could stay on "stopping…" without a result when it ended while the key was
  still down.
- Several solves at once in one program wait for each other where they need the same solver: none fails with "another constructive solve is active",
  no layout depends on the others, and a stop ends only its own solve.
- MCP server: when a solver refuses a part, the message names it by the number it has in the answers, from 1. Before, it named the one before.
- On Linux two versions of the engine loaded in one program no longer crash it.

**C API, C# and C++**
- Outlines with holes out of OBJ, PLY and JSON files: `read_polygons` in C++, `Polygon.Read` in C#, `on_polygons_read` in the C API (core version 28).
  Flat parts keep their place, solids are laid flat. An object without an outline is an error that names it.
- The solver of OpenNest1 and OpenNest2 is also called `OpenNest`: `Solver.OpenNest` in C#, `solver::opennest` in C++. `NoFitPolygon` and `nfp` stay.
- Rhino command: the engine NFP is now called OpenNest. Scripts with `_Engine=NFP` go on.
- `on_nest_solve` does every step of a nest with any of the solvers, `on_nest_options` holds its options; the components, the Rhino command, C#
  `Nesting` and C++ `nesting` use it. The rules around a solve are functions too, for example `on_tidy_fill` (core version 17).
- `on_nest_add_sheet_drawn` and `on_nest_add_part_drawn` take sheets and parts as drawn, with `spacing` and `margin` in the options.
  `on_nest_message` says what a user should know, for example that a sheet was too small (core version 19).
- Several batches with `margin` on the same sheets keep it in every attempt, and their sheets are numbered in the order they are filled.
- `attempts` (1 = one search as before), `sheet_order` and `fewer_sheets` (core version 21) are `Attempts`, `AnySheetOrder` and `FewerSheets` in C#.
  `time_limit` holds for all attempts together; `seconds` 0 of Constructive is 10 seconds, with the search for fewer sheets on top.
- `max_sheets`, `edge_angles`, `strip`, a list of `angles` and `start_angles`; `on_nest_stage` tells what a solve does now (core version 23). Structs of
  older programs are still accepted, and `on_nest_solve` keeps quarter turns as its default.
- `NfpOptions.workLimit` limits a search by work instead of seconds. `nfp_clock_ended` and `on_nest_message` tell when the time ended it.
- `on_bodies_slants` names the slanted edges that Prepare did not engrave (core version 22).
- `on_nest_options.kerf`, and `on_nest_cuts` and `on_kerf_lines` for the lines to cut (core version 25). `on_kerf_room` gives the spacing and margin with
  room for the kerf (core version 26). `Kerf` in C#, `kerf` in C++, Python and the MCP server.
- `on_nest_part_grain` and `on_nest_sheet_grain`, in degrees (core version 26). `Grain` and `SheetGrain` in C#, `grain` and `sheet_grain` in C++.
- `on_check_create`, `on_check_run`, `on_check_finding` and the functions around them, and `on_nest_sheets_grain` (core version 27). `Check` of a result in C#,
  `check` in C++, `check_cuts` in compas_nest, `before_cutting` in the MCP server.

### Commits
- Batches that share sheets: every attempt knows the margin, and their sheets are numbered in the order they are filled

## [2.111.0.0] - 2026-12-26
- Fixed: with a strict order OpenNest2 sometimes left a sheet empty, or a part out, though the part fits there: about one job in twenty on sheets
  of different sizes, one in seventy on equal sheets of which some have holes. In 2.110 too. The layouts of other jobs stay the same, except a few
  with parts limited to more than 8 rotation steps.
- OpenNestConstructive no longer takes minutes on sheets with a finely drawn round or curved edge, but two to three times as long as on a square sheet.
- The tidy finish no longer takes seconds on such sheets, or on sheets with a finely drawn round hole.
- Fixed: when the distance to the sheet edge was set to less than half the distance between parts, parts could lie over the corners or the narrow
  places of a sheet hole and over the inward corners of a sheet such as an L. All solvers were affected: the Rhino command with `Margin`, Sheets with
  a negative `Offset`, and the NFP engine with `spacing` above twice `sheet_spacing` (compas_nest, in all versions so far). Such a part now stays a
  little further away near these corners, so one that is exactly as wide as the strip beside a hole or the arm of an L may no longer fit there with
  a margin of 0. From half the spacing on, as in OpenNest1, nothing changes. C API: `on_sheet_ring` offsets the rings of a sheet.
- OpenNest2 needs about a third less computing time on jobs with curved or finely drawn parts, and half or less on some of them.
  OpenNestConstructive is faster on some jobs, by a third to more than a half. Other jobs take about as long as before. Same rules for the
  parts; layouts can differ slightly.
- The finish of OpenNest1 and OpenNest2 without an order of the parts, OpenNestCollision and OpenNestConstructive now fills free places: parts of the
  sheet with the largest rest and parts left out go where they fit on other sheets, and that sheet is closed up behind a straight cut. No layout
  needs more material than before. With a loose order parts only go to earlier sheets, with a strict order none changes its sheet.
  C API: `on_tidy_settings.reserved`, values 2, 4, 6 and 8 (core version 15).
- OpenNestCollision looks for places in the gaps of earlier sheets faster and closes gaps at the end faster; the layouts stay the same.
- OpenNestCollision prepares each sheet hole once per solve. Jobs on sheets with hundreds of holes take a fraction of the time, with the same
  layouts.
- OpenNestCollision prepares parts and sheet holes faster; the layouts stay the same.
- OpenNest1 and OpenNest2 fill about one point more of the sheet in the same time (33 public jobs, 5 runs each). A layout is judged by the
  sheets it uses and by the rest that one straight cut leaves on the last one. Not with the placements box and squeeze and not with a strict order of parts: there nothing changes. The same seed gives another layout
  than before.
- Boost is no longer part of OpenNest. Layouts of Constructive with parts in holes can differ slightly. The first mode of the NFP engine
  (`mode=0` in compas_nest) no longer misses some holes that a part fits into; its layouts can differ slightly too.
- Fixed: with exact outlines, `mode=0` left out points of finely drawn curves, so parts could overlap by up to about 0.01.
- Fixed: plug-ins and scripts compiled against older versions find `rhino_example`, `nest_sheets`, `geo_to_nest_geo`, `guid_to_nest_geo` and
  `UnrollRhino.Run` again. The old signatures are back beside the new ones.
- Fixed: OpenNest1, OpenNest2, OpenNestCollision and OpenNestConstructive give their result in the same call when a script or another plug-in
  computes them, also as functions through `Rhino.NodeInCode`. Before, one call gave nothing. On the canvas they still solve in the background.
- Fixed: definitions saved before version 2.36 stopped in Sheets, Sheets (Surfaces), Geometry, Geometry (Surfaces) and Geometry (Rhino) with
  "Input parameter index [4] too high" or "GetData() can only be called on a parameter with access set to item". They compute again, and
  Geometry no longer shows a Grasshopper message about the type of its curves.
- Fixed: OpenNest1 with a stored `Reset` = True, the default until version 2.42, gave no result. Such a True no longer counts; a button still
  clears.
- Fixed: the component Options of version 2.12 is back for definitions that contain it. It is not in the menus; NestOptions is its successor.
- Changed: Rhino and Grasshopper show the version of the package for the plug-ins. Before, it was 2.12.0.0, 2.59.0.0 and 1.0.0.0.
- Fixed: on a round or curved sheet with an Offset or a Spacing, OpenNestConstructive stopped with "degenerate integer polygon outer ring"
  and OpenNestCollision did not start its first round for minutes. A sheet hole far smaller than a hair no longer stops Constructive either.
- Changed: a sheet that is smaller than the `Offset` of Sheets or Sheets (Surfaces), or than half the `Spacing` of OpenNest1 and the Rhino
  command, is no longer nested at its full size. It is left out and a warning says so, also for a sheet with a hole that cannot be grown by
  the distance; the other sheets and offcuts are used. With no sheet left there is an error, also when `Copies` is empty.
- Fixed: a negative `Offset` of Sheets made the sheet smaller instead of larger, so an edge distance below half of the gap between parts was not kept.
- Rhino command: press Enter without picking a sheet to type its width and height. New option `Margin`: the distance to the sheet edge, -1 = the same as `Spacing`.
- Rhino command: with the new option `LaserLayers` the result lies on two layers, `opennest_cut` and `opennest_engrave`. Curves in a part on the layer of its outline are cut, everything else is engraved.
- Rhino command: the new option `ReplaceLast` removes the last result when the new one is drawn; one Undo brings it back. For this, every object
  of a result now carries the user text `opennest_result`. Results of older versions have no mark and stay.
- Changed: `Rotations` in the Rhino command is a limit for every part and every engine: with n, parts only turn by steps of 360/n degrees. The new
  default 0 has no limit and gives the layouts of the old defaults. A script with a typed number gets the limit; before, NFP and Collision also used other angles.
  The angles of parts with a limit are exact, also in Grasshopper: before, Collision was off by a few millionths of a degree.
- Changed: a sheet that is too small for the margin, or has a hole that cannot be grown by it, no longer stops the C# class `Nesting`, `nesting` in C++,
  `opennest_job` and the MCP server. It is not used and named in the result, the other sheets keep their numbers. With no sheet left there is an error.
- Fixed: Sheets in Grasshopper 1 goes on with the offcuts alone when the `Offset` leaves no other sheet, as in Grasshopper 2.
- Rhino command: open curves, text and points that were picked but lie in no part are counted by kind and stay selected after the run, so that you find them. Before, there was only one number.
- Rhino command: the new option `Unroll` lays paper models flat before nesting, with the curves and text drawn on them and with fold lines.

### Commits
- Maintenance release (no functional changes).

## [2.110.0.0] - 2026-12-25
- Changed: `Rotations` 1 of OpenNest1, OpenNest2 and NFP in the Rhino command means not turned, as with the other solvers. Before, the
  directions of a part's own edges were tried even then. Old files with 1 can give another layout, and a part that only fits turned stays out.
- Changed: `Fit` of Collision in the Rhino command is `AllParts`: as many sheets as needed. Before, one sheet was filled and the other parts
  were left out; choose `OneSheet` for that.
- Changed: `Collision` of the C# class `Nesting` turns parts to any angle unless `Rotations` is set. Before, the default was quarter turns
  there too; `Rotations = 4` gives them. The default is now -1: 4 steps for the other two solvers, as before.
- Changed: with only `Spacing` set, the C# class `Nesting` keeps the whole spacing from the sheet edge, as Python and OpenNest1 do. Before, it
  was half of it; `Margin = 0` gives that. The default of `Margin` is now -1: the same as `Spacing`.
- Changed: `AddSheet` of the C# class `Nesting` without `copies`, and `sheets` of the MCP server without `count`, now mean as many sheets as
  the parts need. Before, it was one sheet and the other parts were left out. Write 1 for a sheet that exists once, such as an offcut.
  `NestingResult.Sheets` has all sheets; the copies lie to the right of the given ones.
- Fixed: Collision with `Rotations` 1, in Grasshopper and the Rhino command, still turned tilted parts straight when it tidied the layout.
- The Rhino command never runs out of sheets either: before, it stopped at 40 copies.
- Changed: the C++ structs `opennest_nfp` and `opennest_collision` keep their `spacing`, also from the sheet edge. `opennest_collision` now
  follows sheets of any outline, and uses all sheets when `max_sheets` is 0, not 6. The class `nesting` supersedes both.
- C++: the class `nesting` in `opennest.hpp` nests with all three solvers, with the options, defaults and layouts of the C# class `Nesting`.
  `opennest_nfp` also takes the strict order (`input_order = 2`), `add_part` a limit for the rotations of a part, and the result has `overlaps`.
- C# class `Nesting`: `Placement`, `Mutation`, `Population`, `AllRotations`, `Starts`, `Poles`, `Compact`, `Fit`, `LayoutSearch`, `ExactFit`
  and `Restarts`. The defaults give the layouts of before.
- Rhino command: Collision has `Spacing`, and `Fit` also offers GlobalBinPack and GroupAndFill. The spacing is the same value for all engines:
  one set for NFP now holds for Collision too.
- MCP server: `use_holes` false keeps the holes of parts empty, `seed` gives another layout.
- A new test keeps the options, defaults and C functions of all interfaces in step (`research/API_CONSISTENCY.md`).
- The number of sheets can stay empty in Sheets (Copies) and Sheets (Surfaces) (Count), in Grasshopper 1 and 2: the solver takes as many
  sheets as the parts need, also more than 100, and puts the copies to the right. The component itself shows every sheet once, not 100
  times. A number stays a limit, for the material you have. In Sheets (Surfaces) of Grasshopper 1 empty meant one sheet: type 1 to keep it.
  Grasshopper 2 files saved before hold the number 100: clear it.
- New copies never lie on another sheet: not with a negative Gap, sheets of different heights in rows, or several Sheets components.
- OpenNest1 no longer stops at 40 rounds of sheets.
- When a number of sheets is too small, the message says that an empty input gives as many as needed.
- With batches, OpenNestCollision and OpenNestConstructive give out only the sheets they used when the number is empty, not all 100.
- Unroll: curves, lines, polylines, points and text arrive completely and at the right place. Lines stay lines, polylines keep their
  corners, arcs and circles on flat faces stay arcs and circles, other curves come out smooth; before, all became polylines of up to some
  hundred points. On meshes a line over several faces lost most of its length, and a curve that ended on the seam of a closed cylinder
  or cone jumped across the pattern.
- Unroll: a curve over several faces stays in one piece as long as the faces stay joined, and there are no more pieces without length.
- Unroll: with several surfaces and one list, every curve, point and text goes with the surface it lies on. Before, Grasshopper 1 gave
  all of them on every surface, Grasshopper 2 all on the first one.
- Unroll: what lies off the surface, or on a face that could not be laid flat, is named in a warning.
- Unroll: points near the tip of a cone could land beside their place.
- Clipper2, the library for outlines and offsets, is up to date: from 1.4.0 to 2.0.1 with the repairs made after it.
  - A round outline smaller than the distance it is offset inwards by no longer comes back up to twice as large (128 of 192 test
    rings). In Grasshopper a sheet smaller than its Offset still keeps its full outline, as before.
  - An outline without area, such as a line drawn there and back, still never grows when it is offset inwards.
  - Rare outlines on which the old version used up all memory or crashed now run through.
- Grasshopper 2: when two solutions of the document overlapped, a solver could start twice, and its result came twice, empty or as an error.

### Commits
- Grasshopper 2: passes of a solver component run one after the other
- Clipper2 2.0.1 with its later repairs instead of 1.4.0
- Collision with Rotations 1 no longer turns tilted parts straight when it tidies the layout
- Same layout test: sheets as needed
- MCP: tests for sheets without a number, and a bound for the sheets named in placements
- No number of sheets means as many as the parts need: C++ nesting, C#, MCP and the Rhino command
- The C++ structs opennest_nfp and opennest_collision keep the spacing and the sheet outline, and are marked as superseded by nesting
- C# keeps the whole spacing from the sheet edge when no margin is given
- Python Constructive: the table has its new defaults; the MCP server ends jobs with an order as early as before
- C# Collision turns parts to any angle by default
- Rhino command: Collision takes as many sheets as needed by default
- Rotations 1 of the NFP solver means not turned in Grasshopper and the Rhino command
- Options of all interfaces compared, missing ones added, a test keeps them in step

## [2.109.6.0] - 2026-12-24
- OpenNestCollision makes 4 instead of 12 attempts per iteration in its normal mode (Fit 0): the same density in less than half of the
  processor time (19 test jobs, 5 or 6 seeds each). The other Fit modes are unchanged. More iterations use the time better: 11000 instead of 4000 cost as much as before and fill about 2 points more.
  The same seed gives another layout than in 2.109.
- Tidy keeps the rotation limit of every part. In rare layouts with slightly crooked parts, a part limited to half turns got a quarter turn.

### Commits
- Collision: 4 instead of 12 attempts per round in strip runs
- Tidy keeps the rotation limits when it lays crooked parts again

## [2.109.5.0] - 2026-12-24
- OpenNestCollision needs about 30 % less processor time for the same work and gives the same layouts (22 test jobs: 10 to 46 % less).
- OpenNestCollision: on long strips the final compaction could leave two parts overlapping by a few thousandths of a unit (measured:
  0.0044 on a strip 1000 high and 4700 long). The outlines it tested now stay exactly those of the positions it returns.
- Tidy (all three solvers): beside a long part, a sharp corner of a neighbour could end up inside it (measured: 0.11 on parts 5900 long).
  Such moves are now refused.
- Tidy ends by its amount of work, no longer after one second. On a busy computer the same seed now gives the same layout. Usually it
  takes a few tenths of a second, on large jobs up to two. OpenNest2 with a time limit still ends it by the clock.

### Commits
- Tidy ends by its work, not by the clock
- Tidy: no sharp corner inside a long neighbour

## [2.109.4.0] - 2026-12-24
- Cut Lines cuts every part all around, also where it lies on the edge of the sheet. Before, wiring **Sheets** left those lines out. Sheets
  now only sorts the lines, one branch per sheet. The same for `Nesting.CutLines` in C#.
- All Grasshopper 1 examples open without a question in Rhino 8 (tested in 8.34) and Rhino 9. Files saved in Rhino 9 made Rhino 8 ask
  "IO generated 4 messages, would you like to see them?".
- The web service for uploading jobs in a browser is removed. The command-line tool `opennest_job` stays.

### Commits
- Maintenance release (no functional changes).

## [2.109.3.0] - 2026-12-24
- C++ helper `opennest.hpp`: `add_part(outline, copies)` for parts without holes; `opennest_nfp` tries 4 directions per part unless set
  otherwise, as in C#.
- Rhino Objects in Grasshopper 2 gives the same as in Grasshopper 1: also texts, dots, points, meshes, Breps and extrusions, one branch
  of ids per part. Before, it gave only the curves, in one list; files saved with an older version keep the list, now with all objects.
- Rhino Objects, Geometry (Rhino) and Transform Object in Grasshopper 2 take geometry that is referenced from Rhino, not only ids.
  Objects without an id, or no longer in the Rhino document, are named in a warning.

### Commits
- Maintenance release (no functional changes).

## [2.109.2.0] - 2026-12-24
- OpenNestCollision: with sheets of a curved outline and more parts than fit, the solver could stop with an error and place nothing.
  It now places what fits.
- C++ helper `opennest.hpp`: `poll()` before the first layout no longer counts all parts as placed.
- Examples: the Grasshopper 2 files show their result in Rhino as soon as they are solved; they were stored with the preview off. Two new
  zips with the key examples for Grasshopper 1 and 2.

### Commits
- Maintenance release (no functional changes).

## [2.109.1.0] - 2026-12-23
- Same program as 2.109.0. For some hours the package server gave Rhino 9 on Windows the package for Rhino 8, without Grasshopper 2. If OpenNest is missing in Grasshopper 2, update to this version.

### Commits
- Maintenance release (no functional changes).

## [2.109.0.0] - 2026-12-23
- Examples: 48 curved strips on one sheet with OpenNestCollision, in Grasshopper 1 and 2; curved surfaces laid flat with Unroll.
- OpenNestCollision puts jobs that nearly fit on one sheet more often: when the area of the parts fits the sheet and only a little
  is missing, the search goes on from its best layout instead of opening a second sheet, within the Iterations or the time that are
  set. 24 test jobs of 14 parts, 80 % full: 24 on one sheet, before 3.
- OpenNestCollision: with Iterations, the same seed gives the same layout with any number of processor cores. Before, it changed with them.
- [Unroll](docs/components/unroll.md) lays curved surfaces flat with OpenNest's own code: cylinders, cones and every other surface
  that bends in one direction only, exactly to the tolerance. Joined surfaces stay together where they can lie flat, also along curved
  creases; Rhino's unroller gave 20 parts for a folded plate of 30 faces, OpenNest gives one. New inputs **Tolerance**, **Separate** and
  **Rulings**, new outputs **Creases**, **Rulings** and **Report**, at the end, so older files open unchanged. Surfaces that bend in two
  directions are refused with the measured error ("3.2 mm off over 500 mm") instead of being flattened wrongly; surfaces that are
  only nearly developable (up to 1 % in length or area) are laid flat with a warning that gives the numbers. Several Breps into one
  component lie in one row. Grasshopper 2 unrolls every Brep of the input, not only the first.
- C#: the class `Unroll` lays NURBS surfaces and flat faces flat without Rhino; C: `on_unroll_create` (core version 11).
- OpenNest1/2 is faster where its search for exact fits could not help: with more parts than the sheets hold about a third less
  computing time (seven test jobs: 4.2 s before, 2.7 s now, the same number of parts placed), and no extra search when
  the only parts left out are larger than every sheet and no sheet can be saved.
- OpenNestConstructive uses the whole time limit on jobs with holes that parts fit into. It ended at 0.95 of the limit, because a
  twentieth was kept for the last step, which mostly needs some milliseconds.
- OpenNestConstructive compared with 2.99, 2.100, 2.104 and 2.107 on 37 public jobs: with the same work the layouts are the same as in
  every one of these versions, except on jobs with fillable holes, where no job has fewer parts or more sheets. Same work in 30 % less time.
- opennest-mcp 0.4.2: guide and package text for any AI assistant.
- OpenNestCollision prepares the parts faster: about 13 % less computing on jobs with many different outlines of many points. The
  layouts are the same.
- OpenNestCollision: an internal error on one of the solver's own threads (group & fill, the search over several sheets, several
  starts side by side) can no longer end Rhino; the solve returns as failed. `np_nest_multi` no longer lets an error pass to the caller.

### Commits
- ci: the release tries an upload again and completes an unfinished version
- OpenNest 2.109: curved surfaces laid flat in C++, 48 strips on one sheet, faster solvers

## [2.108.0.0] - 2026-12-23
- [Website](https://petrasvestartas.github.io/OpenNest/): short pages with one figure, details in closed rows, one page to install and an
  overview of all components. The guide for developers is now [DEVELOPING.md](DEVELOPING.md).
- Grasshopper 2: the icons are black, as in Grasshopper 1 (white on a dark theme). They were grey.
- [Offcuts first](docs/components/offcuts.md): **Nest Report** has a new output **Rest**, what is left of every sheet behind one straight cut.
  **Sheets** has a new input **Offcuts**: each is used once and before the other sheets. In Grasshopper 1, zoom in and click + on a
  Sheets component of an older file to get the input.
- The Rhino command has the option **Rest**: it draws the rests on the layer `opennest_rest`. Sheets picked from this layer are used once
  and before the others.
- OpenNestConstructive takes sheets of any shape, also different ones. They are filled in their order, one kind after the other. Before, all
  sheets had to be the same rectangle.
- OpenNestConstructive fills the holes of parts with other parts, several to a hole. Four frames with sixteen squares for their holes: one
  sheet instead of two. With the same work it is faster than 2.107 on all 19 test jobs, with and without holes, on some in half the time.
- C#: the class [`Nesting`](docs/api/csharp/index.md) nests with all three solvers, without Rhino and Grasshopper: spacing, margin, holes,
  rotation limits, order of parts, rest of a sheet, report and cut lines. For other programs it is the small library `src/opennest_net`.
- C#: every function, struct and option of the C API is declared and public, for example the later fields of `NfpOptions` (`exactFit`,
  `tidy`, `skipHoles`), `np_nest_multi`, `on_tidy_layout` and names for all values of `NcParams.flags`.
- Fixed: with Element Holes Off, OpenNestCollision and OpenNestConstructive could still put loose parts into the holes of others at the
  end of the solve. With holes off, the last tidying step is now left out for jobs that have parts with holes.
- Fixed: OpenNestCollision with Fit "All parts (group & fill)" could end the whole program when one small part was left over.
- `opennest-mcp` 0.4.1: the SVG written beside a `.pb` file is now a picture for the browser: solid black parts, all sheets, fitted to the
  window. An SVG that you ask for by name is still the drawing to cut. `svg_style` chooses, and the answer says which one it is.
- C API: `on_sheet_rest`, `on_nest_constructive_run`, `on_nest_set_run` (core, version 10).
- OpenNest1/2: parts that fit into the holes of other parts go there, several to a hole and tightly. Every hole is nested as a small
  sheet first (every allowed angle, exact fit included) and a part with its filled holes is then placed as one block; the layout
  is taken only with fewer parts left out, fewer sheets or, with as many, no more length. Four frames with sixteen squares for
  their holes: one sheet instead of two. Jobs without holes are unchanged; a job with fillable holes takes longer (measured: up to
  two thirds).

### Commits
- OpenNestConstructive and OpenNest fill holes of parts, offcuts first, complete C# interface, black Grasshopper 2 icons
- Changelog: parts into holes
- NFP: parts into the holes of other parts, as blocks
- Core version 10: 2.107 has 9 without the functions for offcuts
- Offcuts first: example files, pictures; the command goes on to full sheets with Collision too
- Changelog: offcuts first under Unreleased
- Docs: offcuts first, sheets of any shape for OpenNestConstructive
- Offcuts first: Sheets takes offcuts, Nest Report and the command give the rest, Constructive takes different sheets
- Core: the rest of a sheet as one outline, and different sheets for the part-by-part solver

## [2.107.0.0] - 2026-12-23
- Fixed: OpenNestCollision could put parts up to 0.08 % of the sheet size beyond the sheet edge in files drawn in metres or
  inches. Jobs with sheets below 100 units are now solved enlarged, by the same rule as the other solvers. Files in millimetres
  are unchanged.
- OpenNestCollision and OpenNestConstructive place parts that fill their sheet exactly: when parts are left out, or more sheets
  are used than the area of the parts asks for, the search of OpenNest2 is tried on the same job with quarter turns (fewer where
  the rotations do not allow them) and taken only if it places more parts or needs fewer sheets. Rotation limits of parts hold.
  It takes at most a tenth of the solver's own time, between 0.25 and 3 seconds, and ends at once on Stop or ESC. It is usually done
  in a few hundredths of a second.
- Fixed: Stop during OpenNest1/2 could be lost when it came in the first of several searches of one run (pairs, exact fit); the
  later searches then ran to their end.
- C API: `on_nest_exact_fit` (core, version 9).
- OpenNestCollision, **Rotations** 1: parts are not turned, as in OpenNestConstructive. Before, a part without a limit of its own
  could still end at any angle. All other values work as before; a part's own **Rotations** value still wins.
- Fixed: a new run of OpenNest1/2 could show the layout of the run before for a moment. The preview is now empty until the new
  run has a layout of its own.
- `opennest_job` also places parts that fill their sheet exactly (same search, same limits; events `exact_fit_start` and
  `exact_fit`). Not with `fit_mode` 1 or a margin below half the spacing.
- Fixed: with several sheets the live preview of OpenNestCollision showed the parts of finished sheets as not placed while a
  later sheet was solved. The final layout was right.
- **Input Order** has three choices, [with a picture](docs/components/fixed_order.md). **Off** (default): the solver chooses the order. **Loose**: parts
  are placed in the order they are supplied, a later part may still fill a gap on an earlier sheet; this is what On and True did. **Strict** is
  new: a part that does not fit on the current sheet goes to the next sheet, and no later part goes back. Older files keep their setting,
  and a wired Boolean still works. In OpenNest1, OpenNest2, Nest Options and the Rhino command.
- **Input Order** is also there in OpenNestConstructive and in the command with the engine Constructive.
- `opennest-mcp` 0.4.0: `input_order` takes `off`, `loose` and `strict`, besides true and false, with the solvers `nfp` and `constructive`.
- `opennest-mcp` 0.4.0: `.pb` session files show solid black parts with open holes on a light sheet, names in white. The outlines are unchanged. Above
  100,000 points the file has outlines only, and the answer says so.
- `opennest-mcp` 0.4.0: names and numbers are larger in the picture and in `.pb` files; in DXF and SVG they keep their size.
- `opennest-mcp` 0.4.0: with every `.pb` file an SVG of the same name is written, which opens in any browser. It never replaces a drawing of yours.
- `opennest-mcp` 0.4.0: a DWG file is answered with what to do: save the drawing as DXF.
- C API: `NfpOptions.inputOrder` and `on_nfp_settings.input_order` 2 = strict; `nest_constructive` flags 131072 (loose) and 262144 (strict);
  `on_constructive_settings.input_order`.
- Fixed: parts drawn against each other that overlap by a hair were read as a part with a hole. In Grasshopper 1 they landed on top of other
  parts, in Grasshopper 2 Geometry (Rhino) stopped with an error, as it did for an outline around a circle with a cross. A touching
  neighbour now stays a part of its own.

### Commits
- Release: order of parts off, loose, strict; exact fit in all solvers; preview and unit repairs
- opennest_job: parts that fill a sheet exactly (on_nest_exact_fit)
- Collision: namespace nest renamed to nest_physics
- Collision: np_prof finds unit_scale.h
- Collision: finished sheets stay in the live layout
- NFP: the polled layout is cleared when a call begins
- Collision: Rotations 1 means parts are not turned
- MCP tests: a solver that ends too early shows its own error in test_threads
- opennest-mcp: session files have black parts on light sheets, names are larger
- Input Order in Grasshopper 2 takes a word, a number or a Boolean
- Input Order: Off, Loose, Strict

## [2.106.0.0] - 2026-12-23
- New component [Geometry (Solids)](docs/components/geometry_solids.md) for Grasshopper 1 and 2: a model of flat plates in, parts for the
  solver out. Every plate is laid flat, equal plates are copies of one part, every thickness gets its own sheets, one row per thickness, and
  the numbers on the plates in the model are those of **Label** on the sheets. Bent plates, pockets, open solids and meshes are left out with
  a message that says why.
- The Rhino command takes closed solids in the same way. With **Labels** on, the plates in the model get the same numbers or names.
- Grasshopper 2: OpenNest2, OpenNestCollision and OpenNestConstructive take several Geometry branches. With **Batch** on (default) each one
  gets its own sheets, as in Grasshopper 1. Before, they took one Geometry object only.
- Grasshopper 2: the solvers give out only sheets that hold parts, as in Grasshopper 1.
- Grasshopper 2: OpenNest1 gives the same layout as in Grasshopper 1. It simplified the outlines and used other distances before.
- Files in metres: curved outlines were read with an accuracy of 1 mm, the usual tolerance of such a file. They are now read to 0.025 mm.
  Files in millimetres and inches give the same outlines as before.
- Fixed: in Grasshopper 2 the solvers stopped with "Index was out of range" for parts from Geometry (Rhino). With **Merge**, attributes of a
  second Geometry could land on the wrong parts after a Geometry (Rhino), also in Grasshopper 1.
- C API: `on_plates_create`, `on_plates_counts`, `on_plates_solids`, `on_plates_parts`, `on_plates_destroy`, `on_nest_batch_rows`,
  `on_nest_batch_move` (core, version 8).

### Commits
- Release: Geometry (Solids), Grasshopper 2 solvers with batches, Geometry (Rhino) works in Grasshopper 2
- docs: pictures of Geometry (Solids)
- docs: Geometry (Solids), example files and pictures
- numbers in the model lie on the plate, also on curved plates
- tests for outline sampling and batch messages; command counts only used sheets
- OpenNest command nests closed solids by thickness; OpenNest1 reads and solves the same in both Grasshoppers
- Grasshopper 2: Geometry (Solids); solvers take several Geometry branches as batches and give out only used sheets
- outlines: sampled finer than the file tolerance in metres
- Geometry (Solids): one row of sheets per thickness
- core: batches of one thickness lie in rows (on_nest_batch_rows, on_nest_batch_move); default as before
- Geometry (Solids): default tolerance follows the size of small models
- Grasshopper 1: Geometry (Solids)
- core: flat plates out of solids, with thickness groups and equal plates

## [2.105.0.0] - 2026-12-23
- OpenNest1 and OpenNest2 place parts that fill their sheet exactly: four rounded 300 x 200 parts on a 600 x 400 sheet, parts
  grown by Offset or held apart by Spacing, in millimetres, metres and inches. Before, such a job often left parts out. When parts
  are left out, or more sheets are used than the area of the parts asks for, further searches follow and are taken only if they
  place more parts or need fewer sheets; all other layouts are the ones of 2.104. For sheets with a convex outline.
- Fixed: with **All Rotations** on, two long curved frames that fit on one sheet could get a sheet each (eight frames: 8 sheets
  instead of 3). The layout with the plain angles is now always among those tried.
- Fixed: with a short time limit, pairs and tidy finish could cost placed parts. The
  usual search now runs first with all of the time; pairs and finish only use what is left, at most 0.5 s beyond the limit.
- Outlines with fewer points keep narrow slots open that another part of the job can enter, and dovetail joints.
- C API: `NfpOptions.exactFit`.
- `opennest-mcp` 0.3.0: tidy layouts and pairs of equal parts (compas_nest 0.4), names or numbers on the parts (`labels`, layer `LABELS`), cut
  length and starts of every sheet.
- Docs: [Nest Report](docs/components/nest_report.md) has an interactive example, the solvers in the browser are those of 2.104, and pages no longer
  move when the font arrives.

### Commits
- Release: parts that fit exactly are placed, equal curved parts share a sheet
- mcp 0.3.0: names or numbers on the parts, tidy layouts, cut length and starts per sheet
- mcp: a part that touches the edge of a hole is not read as a hole

## [2.104.0.0] - 2026-12-23
- New component [Nest Report](docs/components/nest_report.md) for Grasshopper 1 and 2: how full every sheet is, the largest empty rectangle,
  cut length and starts, where every part lies and what is left out, as text and as CSV file. The Rhino command prints a short version when it
  is done. C API: `on_nest_report`, `on_report_text`, `on_sheets_of_rings` (core, version 7).
- **Label**: 0 and 8 are open and easy to read, also in small texts.
- OpenNest1 and OpenNest2 are several times faster with circles and free curves: outlines with many points are searched in a form with
  fewer points that is never smaller than the part (holes never larger), so parts cannot overlap. Curved parts may lie apart by up to
  0.1 % of their size, never more than **Tolerance**; straight edges and corners stay where they are. Ten jobs of curved parts: 6 times
  faster, same sheets, used length within 0.3 %.
- Rows of four triangles or trapezoids are also offered with a distance between parts (Spacing, Offset): the parts of a block lie at
  exactly that distance.
- C API: `NfpOptions.thinOutlines`.
- Fixed: the tidy finish could put a part into a hole of the sheet, or over an inward corner of it, when the distance to the sheet
  edge was below half the distance between parts (`on_tidy_layout`, `on_nest_tidy`, `NfpOptions.tidy` with `spacing` above twice
  `sheetSpacing`; compas_nest `tidy_layout`). Every position is now also tested with the part grown by the edge distance against the
  sheet as drawn. Layouts with an edge distance of half the gap or more are unchanged; the Grasshopper components and Rhino commands
  were not affected, they never hand such a pair.
- Docs: a switch shows the interactive examples of the solvers, Geometry, Sheets, Cut Lines and Input Order in Grasshopper 1 or Grasshopper 2, on every
  page. The small definitions are files for both (`small_*.ghx`, `small_*.ghz`). [Label](docs/components/label.md) has an interactive example too.
- Example files `opennest2.ghz` and `sheet_surface.ghz` for Grasshopper 2 without Entwine: it sometimes failed when other files had been open before, and parts were missing.
- Example files `fixed_order.ghz` and `order_of_parts.ghz` for Grasshopper 2 with one nest, only the part numbers as labels.
- Docs: the solvers that run in the browser are those of 2.103, with pairs, rows and the tidy finish.

### Commits
- Release: Nest Report, curved parts several times faster, blocks with a distance
- Nest Report: pictures from the final build
- Nest Report: pictures and example files; label picture with the open 0
- Nest Report: parts in the order of the input, page and changelog
- Nest Report for Grasshopper 1 and 2, summary after the Rhino command
- Nest report in the C++ core: sheet use, parts, cutting, largest empty rectangle, text and CSV
- Label: open 0 and 8, readable at small sizes

## [2.103.0.0] - 2026-12-23
- OpenNest2 pairs equal parts before it searches: two right triangles as a rectangle, two trapezoids as a parallelogram, two L as a block.
  Four triangles or trapezoids in turn are also offered as one row when parts touch (Spacing 0). The usual search still runs in full; the layout
  with fewer sheets, then the shorter one is taken. About 10 % more time. Not with **Input Order**, not for parts with holes.
- The tidy finish pushes the parts to their side of the sheet, so that more of the free space stays in one piece.
- C API: `NfpOptions.blocks`, `on_pair_block` (core, version 6); `on_nfp_settings.tidy` is 1 for the finish, 2 for the pairs, 3 for both.

### Commits
- Release: triangles as rectangles, trapezoids as rows, one compact rest
- core: on_pair_block, two copies of a part as one block for the search

## [2.102.0.0] - 2026-12-23
- New component [Label](docs/components/label.md) for Grasshopper 1 and 2, and option **Labels** of the Rhino command: the number or your own name
  on every nested part, as single lines for engraving. It lies inside the part, clear of holes and edges, is never mirrored, and gets smaller where
  there is little room. C API: `on_place_labels`, `on_move_label`, `on_labels_beside` (core, version 6).
- Sheets of different sizes: a sheet that takes no part is skipped in every mode of OpenNest1 and OpenNest2, also with **Input Order**; thousands of such sheets no longer slow the nest, a skipped sheet does not count in the fitness, the Rhino command draws and counts only sheets with parts, and `opennest_job` reports `n_sheets` as the sheets in use.
- Tidy layouts in all three solvers: when the search is done, loose parts are laid where they share the greatest length with other parts and
  the sheet edge, two equal parts also as one block (two right triangles as a rectangle). Sheets and used length stay as they are. Rotation
  limits hold, a fixed input order is not touched. [Cut Lines](docs/components/cut_lines.md) has less to cut after it.
- Docs: the interactive examples of the solvers, Geometry, Sheets, Cut Lines and Input Order start with a small definition of 4 to 6 objects,
  shown with the real components of Grasshopper 1 on white. Each is a file to download (`small_*.ghx`); the whole example stays beside it.
- Example files `fixed_order.ghx` and `order_of_parts.ghx`: one nest instead of two or three on top of each other, only the part numbers as labels.
- The finish takes some tenths of a second, one second at the most. Round parts stay where they are. ESC and Stop end it too.
- C API: `on_tidy_layout` and `on_nest_tidy` (core, version 5), `NfpOptions.tidy`, `on_nfp_settings.tidy`.
- `opennest-mcp` 0.2.3: solvers of 2.101 through compas_nest 0.3.3: nests with a distance run faster, and the distance is exact in metres and inches.

### Commits
- Release: labels on parts, tidy layouts in all solvers, sheets without parts skipped
- Docs: pictures and example files of the Label component
- fix: Label icon of Grasshopper 2 shows its number
- tidy finish: the box holds for the outlines as drawn, also with a distance between parts
- Docs: page of the Label component, option Labels of the command
- feat: Label component for Grasshopper 1 and 2, option Labels of the Rhino command
- feat: on_place_labels, place and size of a name or number on every part
- changelog and benchmark for the tidy finish
- plug-in test for the tidy finish
- tidy finish: work limit per sheet that follows the real cost
- tidy finish: tests, parts may also stand on their other main edges
- tidy finish: blocks of two, upright parts, entry points for all three solvers
- core: on_tidy_layout, a finish that puts loose parts where they touch most

## [2.101.0.0] - 2026-12-23
- New page [Nest in a given order](docs/components/fixed_order.md): 26 numbered parts go to the sheets one after another. Drag a part to
  another place in the order and the real solver nests again in the browser. With example files for Grasshopper 1 and 2.
- Every component page starts with an interactive example: the finished definition of the example file with its result. Play builds it in a few
  seconds; or drag the wires yourself, press Run and change inputs. The layouts are real results from Rhino 9. The pages have about half the text; pictures and details are folded.
- Example file `order_of_parts.ghx`: OpenNest1 now gets surfaces, so the cut-out numbers are holes and no longer parts of their own.
- **Offset** on Geometry makes far fewer points (a rectangle 16 instead of 40 to 60, a finely drawn circle no more than it had), so nests with an
  offset run two to three times as fast in OpenNest2. The gap is now never smaller than asked for (before, up to 0.4 % too small) and at most 2 % larger.
  Existing definitions with an offset can give another layout.
- OpenNest2: **Input Order** with turned parts, and rotation counts such as 7, 11 or 50, took up to 100 times too long. Fixed.
- OpenNest2: sheets drawn in metres or inches keep the gap exactly. Before, parts could come too close or overlap slightly.
- Docs: [AI (MCP)](docs/mcp.md) is now a guide, for Antigravity, Codex and other programs. Installation step by step, and five recorded talks to play, with all settings
- Cut Lines: much shorter moves between the lines, 14 to 48 % less on our test nests, and no long jumps left over at the end. The number of
  lines and the length to cut stay the same. A closed curve may now start at another of its points.
- OpenNest2: the option **Element Holes** works. Off now leaves the holes of parts empty; before, small parts went in all the same. Fill, the default,
  gives the same layouts as before. In code: `skipHoles` in `NfpOptions`; `useHoles` in `NfpParams` never had an effect and is ignored.
- `opennest-mcp` 0.2.2: `inspect_parts` counts holes on their own layer and names the layer of engravings, before it gave the layer of the part. Part
  names of up to 4 characters are written on the parts in the picture. Tells the assistant that sheets are filled in the order given, so a left-over
  piece goes first, and to offer a picture file where a terminal cannot show one.
- `opennest-mcp` 0.2.2: `constructive` works as in Grasshopper, with the layout search. With a short time limit it now places every part that
  has room; before, some were left out. Needs compas_nest 0.3.2.
- Website: the buttons for GitHub and Ko-fi in the header are visible at every window width.
- Documentation: every solver is explained step by step with figures you can use, and OpenNest1, OpenNest2, OpenNestCollision,
  OpenNestConstructive and OpenNest3D run live in the page. [Which solver?](docs/components/which_solver.md) compares the flat solvers on the same parts.
- Documentation corrected: a seed of OpenNestCollision gives the same layout only with the same number of processor cores.
- OpenNest3D: parts no longer overlap and always keep the **Clearance**, also to the walls. Before, round, slanted and thin parts could reach
  into each other or through a wall, by more than a voxel. Such parts now need a little more room; boxes of whole voxels pack as before.
- Package manager: OpenNest is found by laser, cnc, cutting, sheet, true shape and similar words, with a longer description.

### Commits
- release: the last three package keywords without spaces
- release: package keywords without spaces, and a check for them
- release: exact gaps with fewer points, shorter laser path, OpenNest3D keeps the clearance, Element Holes
- Web: nfp module with Element Holes
- OpenNest2: Element Holes Off leaves the holes of parts empty
- Cut Lines: short moves between the lines
- core: nfp_enlargement next to the clearance outline, for compas_nest too
- core: an outline with nothing to reduce comes back bit for bit
- OpenNest3D: parts never overlap and keep the clearance
- core test: round parts in metres nest as in millimetres
- tests and docs for the clearance outline, odd rotation counts and models in metres
- opennest_job: parts and holes keep the spacing with the shared clearance outline
- core: clearance outline with few points that is never too small; models in metres and inches keep it
- Docs: interactive examples for all example files, made from results of Rhino 9; holes for OpenNest1 in order_of_parts.ghx
- Docs: solver pages cut to figures and tables, measured comparison
- nfp: angles like 57.99 or 360/7 use the convex-piece no-fit polygons too
- Docs: MCP much shorter, buttons below the talk, free and given order side by side
- Docs: MCP as a guide with five recorded talks to play
- Docs: rebuild notes for the live solvers, corrected credits, changelog
- MCP: inspect_parts counts holes and marks on their own layer; short part names on the picture
- Docs: how OpenNest1, Collision, Constructive and 3D work, with figures
- Docs: OpenNest2 explained with interactive figures
- MCP: say that sheets fill in the order given, what MARKS holds, and that a terminal shows no picture
- Docs: the real solvers in the browser, compiled to WebAssembly

## [2.100.0.0] - 2026-12-23
- `opennest-mcp` 0.2.0: `nest` can cut edges that two parts share only once (`cut_shared_once`, spacing 0) and says how much length and how
  many starts it saves. With compas_nest 0.3, round parts nest much faster.
- Grasshopper 2: the plane of Project to Plane has its origin in the middle of the polygon. Before, it could lie beside it.
- Cut Lines: measured with OpenNestConstructive as well. OpenNest2 stays the first choice; see [Which solver](docs/components/cut_lines.md#which-solver).
- OpenNest3D: the preview draws the edges of the placed parts, so they are visible in wireframe views too.
- Geometry with a flat list of outlines: **Copies** and **Rotations** take one value per part, holes are not counted, in both Grasshoppers and
  for all three solvers. A list with one value for every outline, holes included, still works as before and shows a remark. A shorter list
  of different values now repeats over the parts, so such a definition with holes can give another result.
- OpenNestConstructive shows a first layout sooner: where the sheets leave some room, every part is on a sheet after a fraction of a second
  instead of 2 to 8 seconds. On tightly filled sheets it takes as long as before. The final layouts are as good as before.

### Commits
- Release: one value per part in flat lists, first layout of OpenNestConstructive sooner, Project to Plane in the middle
- Constructive: a quick first layout before the search
- Geometry, flat list: Copies and Rotations per part, holes not counted
- OpenNest3D: edges of the placed parts in the preview
- Cut Lines: numbers for OpenNestConstructive, advice corrected
- Project to Plane (Grasshopper 2): origin in the middle of the polygon

## [2.99.0.0] - 2026-12-23
- **New: Cut Lines** (Grasshopper 1 and 2, C function `on_cut_lines`). Parts nested with Offset 0 touch. Cut Lines turns them into
  cutting lines in which every shared line appears once, joined to as few polylines as possible, and reports the length saved.
- **New: OpenNestConstructive**, a third solver for flat parts, in Grasshopper 1, Grasshopper 2 and as **Engine** Constructive of the
  `OpenNest` command. It places part after part on equal rectangular sheets and improves the layout until the time you give is over.
  Holes, rotation limits per part, batches and NestOptions work as with the other solvers; parts can also be turned over (option
  Mirror). See [Which solver?](docs/components/which_solver.md).
- Files made with the old OpenNest Constructive component from a build of the source: the inputs Angles, Mirror and Max Sheets are gone.
  Use the options Rotations and Mirror, and Copies on Sheets.
- **Much faster OpenNest2 with round and curved parts**, in Grasshopper and as **Engine** NFP of the command: a job with discs, rings and
  frames that took minutes takes seconds. The layouts are the same.
- ESC stops the `OpenNest` command while it nests and keeps the best layout so far. Before, the command could not be stopped.
- The `OpenNest` command shows the progress of the Collision engine as well.
- Fixed: in Grasshopper 2, Geometry (Surfaces) and Sheets (Surfaces) could read a surface wrongly the first time, so that a part was left
  out or lost its hole and other parts were placed on it. Every surface is now checked: outline and holes must be its complete boundary,
  otherwise it is left out and the warning names it. Grasshopper 1 has the same check.
- Fixed: the `OpenNest` command stopped without a message when a flat surface with a curved edge, such as a round hole, was selected.
- **OpenNest for AI programs is on PyPI**, first version 0.1.1: `opennest-mcp` nests DXF, SVG and session files (.pb) or plain
  sizes without Rhino. See [AI (MCP)](https://petrasvestartas.github.io/OpenNest/mcp/).
- The OpenNest logo has its original narrow letters again, as outlines, so that it looks the same everywhere.

### Commits
- Release: Cut Lines, OpenNestConstructive, fast nesting of round parts, surfaces read right in Grasshopper 2
- fix(command): a stopped solve says that parts are not placed yet, not that they do not fit
- fix(command): ESC reaches the command through Rhino's own message loop
- docs(figures): parts black on light sheets in both modes, one accent
- fix(surfaces): read outline and holes from a copy, and check that they are complete
- feat(command): ESC stops the OpenNest command and keeps the best layout; test for round parts
- perf(nfp): part-in-hole and part-on-sheet fits without the edge by edge sweep; same layouts
- docs: final example files, pictures and zips of OpenNestConstructive; check_docs reads inputs of shared base classes
- docs: example files and pictures of OpenNestConstructive
- fix(command): flat surfaces with curved edges and round holes
- Cut Lines: shared lines in orange, clear on black parts and light sheets; solver comparison over ten seeds
- docs: changelog of OpenNestConstructive
- docs: OpenNestConstructive in Grasshopper and in the Rhino command, page that compares the solvers
- docs: Cut Lines page with examples for Grasshopper 1 and 2, screenshots from Rhino 9, measured savings
- fix: a cut without shared lines reports 0 saved, not -0
- feat: OpenNestConstructive in Grasshopper 1, Grasshopper 2 and the OpenNest command, in all packages
- feat: icon for the part-by-part solver; no compiler warnings in its bench and tests
- docs: C++ and C# example 13, zero distance and common cut lines
- feat: Cut Lines component for Grasshopper 1 and 2
- feat: on_cut_lines, cutting lines for touching parts with every line only once

## [2.98.0.0] - 2026-12-23
- Fixed: a part longer than the sheet, with its own Rotations limit, is placed when one of its allowed angles fits. Rectangles were left out
  with any limit, other parts with more than 8 angles.
- Fixed: OpenNest2 could give a slightly different layout for the same input and seed, depending on the timing of the processor
  threads. A layout can differ from the one of 2.97 with the same seed; packing and speed are the same on average.
- Rhino 9 packages list the Grasshopper 2 components, so that Grasshopper can find OpenNest for a file that needs it.
- Documentation: screenshots of every Grasshopper definition and of its result in Rhino, and a page about
  [parts longer than the sheet](docs/components/long_parts.md) with an example file for Grasshopper 1 and 2.
- Example files: new ones for OpenNest3D and Transform Object; OpenNestCollision, Inscribe Circle and Unroll for Grasshopper 2 and
  the two collision examples for Grasshopper 1 are repaired.

### Commits
- docs: screenshots of every definition and its result in Rhino; page about parts longer than the sheet (#11)
- docs: new example files long_part, opennest3d, transform_object.3dm; repaired Grasshopper 2 examples; zips rebuilt
- docs: wording for release 2.97; the drawn order-of-parts figure makes way for screenshots
- docs: collision examples nest all parts (option Fit), not one sheet only
- docs: remove the drawn wiring figures, screenshots replace them
- docs: style for screenshots, tabs that follow the Grasshopper version
- docs: page about the MCP server
- mcp: registry entry, release workflow for mcp-v tags, plugin and marketplace, desktop bundle
- mcp: tests with a real client, file round trips and session files
- mcp: OpenNest as an MCP server: inspect, nest, compare, pack, validate; DXF, SVG and session files
- ci: ids of the Grasshopper 2 components in the Rhino 9 packages, so that Grasshopper finds OpenNest for a file that needs it
- fix(nfp): parts with their own rotation limit that only fit tilted are placed (#11)

## [2.97.0.0] - 2026-12-22
- **New: Grasshopper 2 loads by itself in Rhino 9 for Windows.** The Package Manager is all you need; nothing has to be loaded
  by hand any more. On a Mac the manual step stays for now.
- **Fixed: OpenNest2 and OpenNestCollision in Grasshopper 2** stopped with an error when Options was not connected, and in
  files saved with an older release. Pack Objects had the same problem with older files.
- Fixed: a part longer than the sheet that fits only at an angle was left out ([#11](https://github.com/petrasvestartas/OpenNest/issues/11)).
  Keep Rotations empty (0) for such a part; the warning about parts left out now says so.
- Grasshopper 1 and the Rhino command are built for Rhino 8 only and also run in Rhino 9; only Grasshopper 2 is built for Rhino 9.
- OpenNest Constructive is not shown in the OpenNest tab when its solver library is missing, as in the released packages.
- Fixed: the C# console examples passed too short a parameter struct to the solver.
- docs: two new Grasshopper examples: `rotation_per_part.ghx` (fixed, limited and free groups in one nest) and `order_of_parts.ghx`
  (Keep Order and Input Order), and a C++ and C# example with a rotation limit per part and a fixed order
- **Fixed: a stopped OpenNestCollision run lost parts.** Stopping a large job could take half a minute longer and leave out
  parts that fitted. It now ends within a few seconds and keeps every part.
- **Fixed: the whole-job modes of OpenNestCollision keep the time limit.**
- Changed: OpenNest1, OpenNest2 and the Rhino command need about a third less computing time, OpenNestCollision about a
  quarter less. The angle reported for symmetric parts such as rectangles can differ from before.
- **Changed: OpenNest3D is much faster** (48 to 286 times on seven test jobs) and gives the same layouts.
- **Fixed: a part with more than about 1000 curves lost the rest of them** when its curves were sorted.
- Changed: Rhino redraws the live preview only when the layout has changed; Rhino Objects finds the outline of an object faster.
- feat(constructive): the part-by-part solver gives the same layouts faster, most of all with holes in parts; new search options, off by default; it now builds on Linux
- feat(constructive): a longer search over whole layouts, strip packing along one direction, rotations aligned to tilted parts, and simplified outlines that keep notches and straight edges exactly; all off by default and not yet used by the Grasshopper components
- fix(collision): with a sheet margin smaller than half the spacing, parts could stand slightly closer than the margin to the corners of a sheet hole
- fix(collision): a time limit now also covers the passes after the nest
- **Fixed: OpenNest1, OpenNest2 and the Rhino command could place a part inside another one.** It happened mostly with
  parts whose edges fit exactly against each other and no spacing. Versions 2.91 to 2.96 are affected. Layouts can
  differ from before for the same seed.
- **Fixed: OpenNestCollision could turn parts with fixed or limited rotations** when it filled part holes and gaps on
  the sheets. It now keeps the Rotations limit of every part.
- Fixed: OpenNestCollision left out parts although they still fitted, failed the whole nest when one part fitted only in
  a rotation it may not use, and could close deep narrow notches of a part. Layouts can differ from before.
- **Changed: exact nesting of curves with many points is much faster in OpenNest1, OpenNest2 and the Rhino command**
  (about 30 times on test jobs with 120 to 240 points per outline).
- **Changed: Packing "Bottom Left" now is a bottom-left packing** in OpenNest1, OpenNest2 and the Rhino command: every
  part as far left as possible, then as low as possible. Until now it gave the same layout as Squeeze, so files that
  use it get another layout; choose Squeeze to get the old one.
- **Changed: Spacing in the Rhino command also applies to the sheet edge**, as in OpenNest1. Before, parts could touch
  the edge. Nothing changes with Spacing 0.
- **New: Keep Order on Geometry** (default off). It keeps the parts of a flat list in the order you supply them;
  without it the largest part comes first.
- Fixed: opening a Grasshopper 1 file in Grasshopper 2 lost the wires to Attributes of Geometry.
- **Fixed: sheets of different sizes.** OpenNest1, OpenNest2 and the Rhino command stopped at the first sheet that took
  no part, so nothing was placed when a small sheet came first. They now go on with the next sheet of another shape.
- Fixed: a rectangle that fits on the sheet only diagonally was never placed when all parts were rectangles
  ([#11](https://github.com/petrasvestartas/OpenNest/issues/11)).
- Changed: the fast outline mode (exact_nfp 0) now follows the size of the parts, so small parts keep their notches.
- **Changed: Copies in Grasshopper 1.** A shorter Copies list now repeats as a pattern in Geometry, Geometry
  (Surfaces) and Geometry (Rhino), as in Grasshopper 2: 2, 3 over five parts gives 2, 3, 2, 3, 2. Before, the
  missing parts got the first value (2, 3, 2, 2, 2) or, in Geometry (Rhino), every part got 1. **Definitions
  with a list shorter or longer than the number of parts can nest different quantities.** One value, or one
  per part, works as before (in Geometry (Rhino) one value now applies to all parts).
- Fixed: with "Memory load *.GHA assemblies using COFF byte arrays" ticked in GrasshopperDeveloperSettings, the
  solvers did not find their library and gave no result (Rhino 8 with .NET; Rhino on .NET Framework still needs
  the box unticked).
- Fixed: OpenNest1, OpenNest2 and OpenNestCollision ended without output and without a message when a solve
  failed. They now show the reason, and how many parts were left out.
- Fixed: Geometry (Surfaces) in definitions from older versions, including the example file, stopped with
  "GetDataTree() can only be called on a parameter with access set to GH_ParamAccess.tree".
- Fixed: empty, invalid or open curves and surfaces without a boundary stopped the Sheets and Geometry components
  with "Object reference not set". They are now left out and named in a warning. An open sheet polyline is closed.
- Sheets and Sheets (Surfaces) take curved outlines. OpenNest1 takes circles, rectangles and extrusions, which it
  left out without a message.
- Fixed: Rhino Objects stopped on deleted objects and on outlines that are all curved. Components no longer need an open
  document, for example in Rhino.Compute; only Text and baking do.
- Fixed: Unroll read text only when points were connected too, and did not take a surface.
- Fixed: Inscribed Circle rounded coordinates to whole units, so small outlines gave wrong or no circles.
- Fixed: OpenNest1 with Tolerance 0 nested the convex hull of every part, so notches were lost. 0 now means outlines
  as drawn. Layouts made with 0 change.
- Fixed: ESC during a batch nest with OpenNestCollision ended only the running batch. It now stops all of them.
- **Fixed: batches that share a sheet branch** were placed on top of each other, in OpenNest2 and OpenNestCollision.
  Every batch without its own sheet branch now gets a copy of the last one, placed to the right of all sheets. **In
  definitions with several geometry branches and one sheet branch, the second and later batches move.** Definitions
  with one sheet branch per batch do not change.
- **Fixed: Sheets output of OpenNest1 and OpenNest2 (Grasshopper 1).** It listed the first sheets, even if others were
  used, for example when no part fits on a small first sheet. It now lists the sheets that hold parts, and Sheet Id
  counts through that list. **Sheets and Sheet Id change in definitions where an earlier sheet stays empty.** The
  placement of the parts does not.
- Fixed: Pack Objects ignored the tolerance value. Above 0 it now tries turns in steps of that angle.
- Changed: Box Packing uses a new packer. It fills containers better, has no size limit, and leaves out boxes
  that do not fit (with a warning) instead of returning nothing.
- **Changed: Grasshopper 2 needs Rhino 9.** The plug-in is built for the released Grasshopper 2. The packages for Rhino 8 no
  longer contain Grasshopper 2 files. Grasshopper 1 works in Rhino 8 and 9 as before.
- **Changed: the options of OpenNest2 and OpenNestCollision in Grasshopper 2 are in the input panel** of the component, no
  longer on the component. They are now saved in the file. Batch and Sheet Font are gone there, they had no effect.
- Fixed: opening a Grasshopper 1 file in Grasshopper 2 mixed up Options and Iterations of the solvers and lost the wires
  to Rotations, to more than one Attributes input, to more than two Merge inputs, and Nest Options.
- **Fixed: surfaces with curved edges disappeared without a message** in Sheets (Surfaces) and Geometry (Surfaces) of
  Grasshopper 2. Curves and surfaces that cannot be used are now named in a warning.
- Fixed: Transform Object in Grasshopper 2 moved the object again with every solution. It now moves it once each time Run
  turns true, and Undo takes it back. Text no longer writes to the Rhino document.
- OpenNest1 in Grasshopper 2 can be cancelled. Merge in Grasshopper 2 has a + for more inputs.
- Grasshopper 2 icons follow the light and dark theme.

### Commits
- ci: the Yak tool also needs the .NET 10 desktop runtime
- build: Grasshopper 1 and the Rhino command for Rhino 8 only, Grasshopper 2 for Rhino 9; current Yak tool
- docs: example files tried in Rhino 9; hide OpenNest Constructive when its solver library is missing
- feat(grasshopper2): loads by itself in Rhino 9 for Windows; fix empty Options and files of older releases
- docs(grasshopper): neutral date in the two example files
- docs(grasshopper): examples for rotation limits per group and for the order of parts
- docs(examples): C++ and C# example with a rotation limit per part and a fixed order
- nfp: of equivalent angles the smallest is evaluated; speed notes
- research: where the time goes in the collision solver, what changed, what is proposed
- speed(collision): gap filling skips a search that failed for a copy of the same part on that sheet
- fix(collision): a stopped run ends at once and loses no part
- tools(collision): np_prof --cancel-at stops the solver after some seconds and profiles what runs after the stop
- speed(collision): parts with a loss are found in one pass over the pair matrix per round
- research: where the time goes in the tests, the core, the 3D engine and the part-by-part solver
- tools(collision): np_prof_report --phases prints one table of the solver's phases
- fix(opennest_job): the two stages of modes 2 and 3 share a time budget (40 % / rest)
- fix(collision): mode 3 keeps a time budget: chains and baseline share it, strip runs stop at the phase end
- bench3dm: the geometry test runs with the current rhino3dm
- tools: one command builds the engines and runs the quick or the full set of tests
- bench3dm: two engine tests run without a Windows build
- nfp: the validity sweep fails when a layout is invalid
- nfp: test of the symmetry order used to skip equivalent angles
- nfp: angles at which a symmetric part looks the same are evaluated once (changes layouts)
- input order test: one-thread runs use one thread, two processes, --quick
- opennest_job: say so when the wall time ends before there is a layout
- test(collision): np_speed_equiv_test compares every speed short cut with the plain code (randomised)
- speed(collision): point in polygon skips edges clearly above or below the ray; pole search takes one square root per node
- speed(collision): edge against the four quadrants decided per column and row when no bisector is needed
- speed(collision): engine restore finds an obstacle through its part key, not by n x n comparison
- docs(gh2): Grasshopper 2 needs Rhino 9, which is released
- fix(gh2): Rhino Objects without closed polylines gives an empty result instead of an error
- ci(gh2): Grasshopper 2 only in the Rhino 9 packages
- test(gh2): check the Grasshopper 2 plug-in without Rhino
- nfp: remember that a part does not fit a sheet at an angle
- nfp: an orientation with no free position on a sheet is not tried again on that sheet
- refactor(gh2): icons through the SVG reader of Grasshopper 2
- fix(gh2): follow the rules of the Grasshopper 2 guide in every component
- nfp: contact scoring tests only the edges near the candidate (same sums, 12 % less CPU)
- feat(gh2): build on the released Grasshopper 2 of Rhino 9
- components: objects are matched to outlines through their boxes
- nfp: NFP_PROFILE=2 prints best fitness per generation and how many individuals were new; notes
- speed(collision): quadtree registration moves child obstacles instead of copying their edge lists
- speed(collision): pole sums stop once a pose is certainly worse; collector is a stamped list
- speed(collision): equal outlines are prepared once (Copies input)
- speed(collision): progress listener reads the snapshot, no engine rebuild per report
- tools(collision): np_prof harness, stack sampler report and operation counters that compile out
- preview: Rhino redraws only when the layout has changed
- fix(geometry): sorting kept only the first 1001 curves of a part
- core: the escape scan of curves skips far segments (same values)
- core: benchmark with checksums, to compare two builds
- 3D: equal orientations and hopeless copies are not searched again
- 3D: no zero padding, real transforms, empty rows left out
- 3D: distance field reads memory in order (same values)
- 3D: bench that compares two builds of nest_spectral bit for bit
- nfp: fixed-work timing tool and NFP_PROFILE work counters
- nfp: simplifiedSearch with copies wrote transforms to the wrong copies
- nfp: notes on bottom-left, the union defect and old-versus-new quality
- fix: fixed and limited rotations kept by the hole and gap passes, metre jobs, sheet corners, false overlap verdicts, leftover parts
- nfp: sweep tool covers rings, holes, sheet holes and many-point curves; equivalence test on more shapes
- nfp: fix levelled union of convex pair sums (holes of one group cancelled another group's fill)
- nfp: research notes for the validity, speed and search work
- nfp: bottom-left placement as placementType 3 (0 to 2 unchanged)
- nfp: convex-built NFPs keep the vertex-to-vertex positions on their outline as candidates
- docs(research): forum complaints, plan, and a test for sheets of different sizes
- nfp: levelled union of convex pair sums, bounding-box filter in contact scoring
- docs: new page Common problems, from the questions on the forum
- fix(gh): Rhino Objects and curve helpers without a document, with deleted objects or curved outlines
- fix(gh): circles, rectangles and extrusions count as outlines; GH2 names open curves it leaves out
- fix(gh): inputs that cannot be nested are left out and named, instead of stopping the component
- fix(gh): Unroll takes surfaces, and text without points
- nfp: exact pass of simplifiedSearch shares NFPs between copies; simplify_bench.py
- fix(nest): batches that share sheets no longer overlap; NFP lists the sheets really used
- fix: a sheet that took no part stays in the sheet output of the no-fit solver
- fix(gh): show why a solve failed and how many parts were left out
- fix(gh): find the solver libraries when the plug-in is loaded from memory (COFF)
- docs: how to run the web service unit tests
- fix(gh): Geometry Srf in definitions saved before Attributes became a tree
- docs: where the all-in-one build puts the libraries
- docs: Simplify component returns the simplified curve
- docs(opennest1): placement and rotation notes below the table
- docs: component, sheet and Rhino command pages match the code
- docs: developer page describes the C++ core, Linux builds and the tests
- docs: new page Speed and outline detail, with a real solver figure
- docs(tooltips): correct Offset, Simplify, Hull, Batch, Packing, sheet and packing texts (text only)
- nest_physics: outline cap in both directions (a deep narrow notch is no longer closed), NP_EXPL_STEP0, NP_STRIP_FULL_BUDGET
- nfp: shape-keeping simplification, search on simplified outlines with an exact final pass, per-part placement rule
- docs: audit, changelog and rules after the migration
- fix(opennest1): Tolerance 0 nests the outlines as drawn, not their convex hulls
- fix(core): CoreNative.cs compiles on its own again (nest_geo_harness links it)
- chore: delete the old C# that the C++ core replaced
- test(core): stored results for the ported pieces, rules for nests, batches and stop
- test(core_parity): whole NFP, collision and constructive nests, old C# against C++
- refactor(constructive): checks, input arrays and transforms of OpenNestConstructive run in C++
- refactor(collision): input arrays, batches and result of OpenNestCollision come from C++; ESC stops all batches
- refactor(nfp): tries, batches, input order and transforms of the NFP nests run in C++
- feat(core): nesting jobs, from sheets and parts to engine input and world transforms
- fix: four older bugs; new box packer written from scratch
- nfp: exact-mode validity sweep tool; layout-derived orders (jostle) as a config option, off
- nfp: search extras respect inputOrder (replaces the interim orderSearch switch)
- docs: audit, GH2 output differences stated per component
- fix(nfp): input order rounds the angle the sweep computed instead of recomputing it
- feat(gh,command,wrappers): Input Order option for the NFP solver
- feat(nfp): option to keep the input order (nfp_nest_ex, NfpOptions.inputOrder)
- docs: audit updated with the state after the migration
- fix(command): pass Compact as an int so opennest_commands builds again
- nfp: end-to-end test for the fu exact-mode overlap (bare boundary sweep); placement-policy gene (off)
- fix(capi): nfp_text_to_polylines reads UTF-8
- refactor(core): sheet copies, overflow row and slit sides in C++
- fix(nfp): input order rounds the angle the sweep computed instead of recomputing it
- refactor(core): outline simplification in C++
- nfp: orderSearch master switch; optional duplicate avoidance, insert mutation, clean fitness (all off by default)
- refactor(core): box packing in C++
- refactor(core): oriented bounding box and 3D convex hull in C++
- nfp: research knob for the height term of the gravity score (NFP_X_HEIGHTWEIGHT), default unchanged
- docs: show how to give groups of parts different rotation limits
- feat(gh,command,wrappers): Input Order option for the NFP solver
- feat(nfp): option to keep the input order (nfp_nest_ex, NfpOptions.inputOrder)
- fix(command): pass Compact as an int so opennest_commands builds again
- fix(gh,nfp): per-part Rotations limits hold for every part
- refactor(core): hull, ring area, sheet frame, sheet rows and inscribed circle in C++
- fix(gh,nfp): per-part Rotations limits hold for every part
- fix(gh,nfp): per-part Rotations limits hold for every part
- docs: describe the Input Order option of the NFP solver
- docs: draw only connected objects in the wiring figures
- nfp: pair NFP from convex pieces (two orders of magnitude faster); ring/disc and equivalence tests
- docs: bring the source READMEs up to date
- docs: document missing components, example files, C API, job and web service
- docs: figures from real solver output and example files
- docs: add script-made Grasshopper files for NestOptions and Constructive
- examples: add multi-sheet, constructive and 3D code examples
- feat(core): C++ core for shared geometry; ring offset and curve sampling moved from C#
- nfp: fix parts placed inside other parts (deep-overlap hole fused with the NFP outline); symmetric NFP cache; Clipper inner-fit
- build: nfp_nest can be added with add_subdirectory
- docs: update 9 GH1 and 4 GH2 example files to the versions in the example zips
- docs: audit of algorithmic code in C# and Python
- nest_physics: fix the overlap missed by the final compaction; keep-out aware placement limit
- nfp: headless job driver with independent validation, one thread cap (NFP_THREADS), section timers
- nest_physics: checkpoint of the sparrow / jagua-rs 2.0.0 sync (recovered after a crash)
- chore: move constructive reference archive to private records and use neutral wording
- chore: neutral names for the reference-nester benchmark tools and labels
- fix(opennest_job): solver-safe clearance geometry; feat(service): single-user edition
- feat(service): Render blueprint and SIGTERM shutdown
- feat(service): OpenNest web service, browser page and session_viewer previews
- wip: solver, Grasshopper and benchmark work from Oct 2026
- feat(opennest_job): headless JSON job runner for Linux/Windows servers

## [2.96.0.0] - 2026-09-07
- Add GitHub Sponsors FUNDING.yml

## [2.94.0.0] - 2026-08-13
- fix(nest,gh,packaging): multi-sheet rect nesting, OpenNest1 spacing, net48+Core in one package

## [2.93.0.0] - 2026-07-23
- chore(gh): silence per-solve "gravity" + "[nfp_nest] parts=" prints (OpenNest1/2)

## [2.92.0.0] - 2026-07-23
- chore(gh): remove per-run console diagnostics from OpenNest2/OpenNestCollision

## [2.91.0.0] - 2026-07-22
- fix(gh): Run=false now outputs nothing and clears the previous nest (was: held last result)

## [2.90.0.0] - 2026-07-22
- feat(gh): per-branch sheets, batch-keyed outputs, per-branch attributes
- fix(nfp): converged-stop default, sheet-relative outputs, rect-void fast path
- fix(nfp): enforce time budget and cancel INSIDE a generation
- fix(nfp): nearest rounding in Minkowski convolution scaling
- bench(nfp): blobs datasets, split oob_area metric, wire exactNfp
- feat(gh): branch-based batch nesting for OpenNest2 + OpenNestCollision
- OpenNest batch: each Geometry object = a batch + detection diagnostic
- OpenNest batch: one batch per sheet + default Batch ON
- OpenNest: fix OpenNest1 tree-input crash + use ALL sheet objects (not just the first)
- OpenNest: batch nesting (OpenNestCollision) + fix the multi-tree infinite hang
- Consolidate OpenNest3D into opennest_2 (drop standalone opennest_3d plugin)
- nfp_nest: GA early-exit, rectangle fast-path, exact-Minkowski voids

## [2.89.0.0] - 2026-06-19
- bench(nfp): add --packDemo mode exercising nfp_pack + nfp_offset_polygon

## [2.88.0.0] - 2026-06-19
- fix(attributes): robust per-part matching, fix hole duplication, add {part;port} output
- 3d-nest: exact voxel-overlap guard before placing (fix GPU float-FFT intersections)
- 3d-nest: Correlator (cached tray/phi FFT + persistent plan) + speed diagnostic
- 3d-nest: optional cuFFT GPU backend for nest_spectral (GPU when available)
- 3d-nest: full param names, quinary exposure row, grey/black icon
- 3d-nest: OpenNest3D icon = the OpenNest logo extruded into 3D
- 3d-nest: rename component to OpenNest3D (full names) + add SVG/PNG icon
- 3d-nest: opennest_3d - Grasshopper plugin for the nest_spectral 3D solver
- 3d-nest: nest_spectral C ABI + CMake DLL (Phase C) - the engine is complete
- 3d-nest: solid mesh voxelizer (Phase B)
- 3d-nest: CPU spectral packer core (Phase A) - cuFFT ported to pocketfft
- 3d-nest: research the 3D mesh-mesh nesting landscape for a nest_spectral engine
- docs: rename the three API nav sections + index titles to 'C++ Examples', 'C# Examples', 'Python Examples' (they are example galleries, not API references); landing-page links + the doc generator updated to match
- docs: add standalone Python example downloads (zips) to the OpenNest site

## [2.87.0.0] - 2026-06-17
- docs(home): add 'OpenNest in numbers' infographic (downloads-vs-users chart + world map)

## [2.86.0.0] - 2026-06-15
- docs: sync component Input/Output tables with current components

## [2.85.0.0] - 2026-06-15
- docs

## [2.84.0.0] - 2026-06-15
- docs
- docs(home): scale the Ko-fi button to 125%

## [2.83.0.0] - 2026-06-15
- docs(home): use the official Ko-fi widget button

## [2.82.0.0] - 2026-06-14
- docs(home): nicer coffee-cup icon + thicker pink outline on the ko-fi pill

## [2.80.0.0] - 2026-06-14
- docs(home): subtle pink ko-fi pill (black text) instead of the badge image

## [2.79.0.0] - 2026-06-14
- docs(home): add the OpenNest logo above the intro paragraph

## [2.78.0.0] - 2026-06-14
- docs: inline header tabs (one-line header) + rewrite Build & Publish

## [2.77.0.0] - 2026-06-14
- docs: fix 3 broken download links (filename mismatches)

## [2.76.0.0] - 2026-06-14
- docs: professional left nav — drop toc.integrate, add section tabs + instant nav

## [2.75.0.0] - 2026-06-14
- docs: tighten Python example download wording + nav "API"->"Examples"
- docs: rename the three API nav sections + index titles to 'C++ Examples', 'C# Examples', 'Python Examples' (they are example galleries, not API references); landing-page links + the doc generator updated to match
- docs: add standalone Python example downloads (zips) to the OpenNest site

## [2.74.0.0] - 2026-06-14
- docs
- docs(grasshopper2): swap deleted gh2_1/2/3 screenshots for opennest2 + opennest_collsions
- docs(grasshopper2): Rhino 9 WIP manual-install walkthrough + screenshots

## [2.73.0.0] - 2026-06-14
- Improvements of solvers, options component, unify api across python, cpp, csharp, rotations options, run two solver in parallel
- docs/api/python: restructure into the same 8-example layout as the C++ and C# pages (split the monolithic python.md into an Overview + one page per example: 01 collision, 02 nfp+ga, 03 live animation, 04 clearance offset, 05 attributes, 06 pack array, 07 pack distance, 08 text). Mirrors the compas_nest examples; keeps the hero image and the full Rhino 8 Script Editor context (# r: compas_nest install, Scene drawing, install paths, API reference). mkdocs nav + landing-page links updated
- examples: one download project per example instead of per-OS (CMake/.NET build natively on every platform from the same sources - not cross-compiling; the only per-OS bit was the launcher). Each NN_name.zip now carries both run.bat and run.command (run.command marked executable for macOS); 16 zips instead of 32, doc download links updated
- docs/api: full 8-example C++ and C# suite mirroring the compas_nest examples (01 collision, 02 nfp+ga, 03 live animation, 04 clearance offset, 05 attributes, 06 pack array, 07 pack distance, 08 text), every example proven to compile + run.
- GH2: resolve opennest_2 (the GH1 payload) in the Rhino plug-in load context
- GH2: ship the portable net8.0 build (no WindowsDesktop.App), not net8.0-windows
- GH2: minimal deps.json so the plugin loads on Rhino 9 (THE fix, confirmed)
- Add install_gh2_r9.ps1: deploy GH2 plugin to Rhino 9's Components folder (the supported way)
- GH2: ExcludeAssets=runtime on Grasshopper2 so the .rhp loads on Rhino 9 (the real fix)
- GH2: load WhenNeeded so Rhino doesn't fail it at startup
- GH2: load cleanly from a Yak package on Rhino 9 (no plug-in popup)
- GH2: add a minimal Rhino PlugIn shell so the .rhp loads without a popup
- publish: ship OpenNest_GH2 as a separate rh9 Yak package (Rhino 9); commands target net8
- docs: numbered, minimal C++/C# example pages with cross-platform downloads
- GH2: add per-part Rotations input (before Attributes) to Geometry + Geometry Surfaces
- GH2/Rhino 9: retarget opennest_gh2 to net8.0 + Rhino-9 GH2 SDK; separate rh9 yak package
- Geometry (Surfaces): add per-part Rotations input (before Attributes)
- docs: split C++ and C# API into individual per-function example subpages
- untrack stray out.svg demo outputs (gitignore them)
- Add NestOptions component (GH1) + Options input on OpenNest2 & OpenNestCollision
- OpenNest1: Spacing now offsets the parts + sheets upstream (it takes raw polylines)
- Geometry component: move Rotations input BEFORE Attributes (GH1 + GH2)
- resolve nfp_research merge: favor nfp_research for all NFP/rotation code, keep physics spacing fix
- checkpoint before nfp_research merge: per-element rotation (both solvers) + spacing-offset moved upstream
- dead-code sweep batch 3 (docs): cpp.md/csharp.md signatures updated for part_rotations + new nfp_pack / nfp_offset_polygon sections, Engine='cs' references removed, geometry.md documents the Offset and new per-part Rotations inputs, opennest2/collision pages note the per-part override, example console apps (cpp+csharp) fixed to the new ABI, stale minkowski engine-list refs fixed, CHANGELOG Unreleased entry covering correctness fixes + density gains + Rotations + new C functions + managed-solver removal
- dead-code sweep batch 2 (C# managed solver removed, ~4500 LOC; all 4 projects build clean): the Engine='cs' branch was UI-unreachable (every component hard-codes the native engine) and still contained the bugs fixed in C++. Deleted: rhino_example cs-branch + NumberInputForm + Engine field, the DeepNest placement worker (Background.cs reduced to the 4 live static utilities), C# GeneticAlgorithm/SvgParser/RawDetail/DxfParser/LineElement/MinkowskiWrapper (minkowski.dll interop)/example_default_input files, SvgNest launchWorkers/ResponseProcessor/toTree/cloneTree/cleanPolygon + solver fields, NestingContext cs-solver members + sample-data cluster (now data+init only), 4 dead load_sample_data overloads + AddPolygon/AddSheet helpers, nest_geo offset_boundaries/duplicate_openlines_and_flip/MergeWith, BBPolyline + sort_by_curve_ends files. VERIFIED-LIVE and kept (finder false-positives): ConvexHull2D (PCA component), extend_openlines (geo_rhino), SvgPoint/D3/Simplify, guid_to_nest_geo
- dead-code sweep batch 1 (C++ engine, ~1400 LOC removed, placements verified bit-identical): JS-port orbital-NFP cluster in GeometryUtil (never wired in - the engine uses Minkowski convolution + Clipper2), NestingEngine simplifyFunction's unreachable legacy tail + its helper cluster (GetMinimumBox/ClipSubject/exterior/...), GeneticAlgorithm refuted heuristic paths (adaptive/SA/clustering/tournament - the canonical scheme is now THE scheme), NfpWorker NewMinkowskiSum/shiftPolygon/inpairs/DisplayProgress, HelperTypes NfpKey/NonameReturn/PolygonTreeItem/mergedLength-chain/dead fields, NFP.h C#-mirror members never called (GetXml/ToString/Center/Area/slice/offsetx...) + Sheet/RectangleSheet, NestingContext AddSheet/AddRectanglePart/GetNextSource, NestConfig knobs with no engine reads (scale/exploreConcave/mergeLines/clipByHull/clipByRects/rotation_limit - ABI fields stay, map to nothing)
- per-element Rotations attribute end-to-end (user request: mixed rotation constraints in ONE nest - freeform parts 360, rectangular parts 4): optional Rotations input on the Geometry component (GH1 by-name lookup so old files keep working; GH2 fixed port), nest_geo.rotations plumbed like copies, both C-APIs gain part_rotations[] (0/NULL = exactly current behavior); NFP engine: NFP.rotationCount through all clone sites, per-part GA gene draws + placeParts orientation stepping + gene snap-to-grid enforcement (order mutation swaps placements but not positional rotation genes); physics engine: build_part maps N>0 to RotationRange::discrete_of (1 = fixed), 0 = continuous as before. Bench file format: 'part <qty> <rotations>'; verified locked part stays at 0 deg while others rotate, overlap=0, and no-override placements are bit-identical
- P3 strip-width shrink REFUTED (v1 50/50 r=3%: concave -0.39; v2 75/25 r=1%: concave -0.92, reverted): mechanism confirmed on 1/10 seeds (+0.66pp when a level lands) but the GA-greedy cannot re-establish feasibility at W*(1-r) within affordable slices - the engine is generation-throughput-bound at 10s. sparrow-style shrink needs temporary-overlap exploration + separation = the nest_physics paradigm; documented the NFP-solve -> physics-compress hybrid as the cross-branch breakthrough path
- P3-slide KEPT (weak): continuous slide-to-contact refinement in compactPlacements - ray-cast from the current position toward origin (left/down/diagonal) to the first feasible-boundary hit, presample+ternary the score along the ray, accept on improvement with landing-feasibility insurance. Vertex-replace can only reach feasible-region vertices; the per-ray optimum is usually mid-edge. concave +0.39pp batch1 / +0.03 batch2 (pooled +0.21pp), rects neutral, ZERO regressions in 20 cells, wall unchanged. Default on (config.slideCompaction, non-faithful). Design + two adversarial code-verified reviews from the breakthrough-design workflow
- P3 hull-growth term REFUTED at w=1 (rects neutral, concave pooled +0.06 inside noise band; reverted)
- Phase 3 wrap: contact lever kept (rects +0.89pp cumulative), es4-under-contact refuted, measurement wall documented (concave batch variance ~0.4pp needs 10+ seeds or ESICUP data); remaining survey levers ranked - warm-start 2-opt/beam (+3-6pp lit), pocket minimization (+2-4pp), NFP-edge sliding compaction (+1-3pp), and the sparrow-style two-phase compression paradigm (+8-15pp) which architecturally converges with the nest_physics engine
- P3-contact tolerance 0.2% -> 1%: wider near-tie set lets contact act more often; rects +0.35pp (.9064->.9099), concave +0.1pp pooled over 10 seeds (batches split +0.41/-0.25). Cumulative session: rects .8832->.9099
- P3-contact KEPT: touching-perimeter re-ranking of near-tie candidates (non-faithful, bbox modes) - collect all candidate positions, then among those within 0.2% of the best bbox/gravity score pick the one with maximum contact length against placed parts + sheet (Burke et al. touching perimeter; collinear-overlap segment math with AABB prefilter, capped at 64 evals). Fixed 10s budget: rects +0.54pp (.9010->.9064), concave +0.21pp on fresh seeds / -0.14pp on batch1 (noise), rings pinned; wall unchanged
- Phase 2 wrap: config sweeps refuted (edgeSamples 2 and pop 30 already optimal at fixed budget; production pop=120 LOSES 0.59pp to 30 - recommend the GH plugin send ~30) + HEADLINE at fixed 10s budget vs the post-bugfix engine with old defaults: rects +1.78pp (.883->.901), concave +3.59pp (.643->.679), rings pinned by host arrangement; nfp_nest.dll builds clean with all kept levers
- Q6 REFUTED (both variants, reverted): fitness re-normalization - the GA is rank-based so the old mixed-unit fitness already ranks single-sheet layouts by its dominant 2w+h term; pure-width helped rects (+0.72pp) but hurt concave (-0.4pp twice), normalized (2wFrac+hFrac)/3 hurt rects (-0.70pp); no universal winner on the re-weighting axis. Q5 logged
- Q1+Q5 KEPT as engine defaults: tryAllRotations=true (concave +1.78pp, rects +0.35pp at fixed budget) and compactionPasses 2->4 (10-seed sweep: 4 >= 2 everywhere, concave +0.6pp; 2 was the worst of {0,2,4}). C-API now honors -1 sentinel for tryAllRotations like the other placement knobs; NOTE the GH plugin still sends explicit 0/1 - flipping the component default is a follow-up on the C# side
- Q4b KEPT: origin-anchored gravity pull (non-faithful) - gravityWeight distance to the sheet origin instead of the layout centroid in placeParts + compaction. The centroid pull scattered parts mid-region wherever bbox growth tied (hole islands fragmented); origin pull packs bottom-left globally AND inside holes (probe: 4 fillers now 2x2 corner-aligned in a 200^2 hole). Fixed 10s budget vs q1-allrot: rects +1.20pp, concave +0.32pp, rings neutral (rings strip width is host-bound)
- Phase 2 log: Q1 KEPT (tryAllRotations at fixed 10s budget: concave +1.78pp, rects +0.35pp, rings neutral - recommend flipping the plugin default), Q3 REFUTED (diverse seeded GA initial orders: no gain, concave -0.24pp, reverted). KEY Q2 finding: hole-fill already works post-Type-fix (probes out/holetest*.txt) but in-hole placements FRAGMENT the hole - global-bbox score is indifferent inside islands, gravity pulls to layout centroid, tie-breaks use rotation-frame shift; next lever = in-island bottom-left bias
- S5: wire the dead sheetNfpClipperCache (sheet-IFP clipper conversion memoized per source+rotation, populated in serial Phase A so candidate threads only read) and replace the inpairs O(n^2)-inside-O(n^2) linear scan with an unordered_set keyed by makeProcessKey in both pair-collection sites. Placements bit-identical; concave -17% cumulative wall vs pre-S1
- S3: fast squeeze-mode hull scoring - replace the per-candidate clone(allpoints)+getHull (full re-sort + alloc per position) with a merge of two PRE-sorted point sets (layout hull sorted once per part, part points once per rotation candidate) running the same D3 monotone chain and shoelace order. Placements bit-identical on all datasets/modes; squeeze wall -51% (7.6s->2.5s vs pre-S2 on concave gens10 pop20)
- Phase 0 baseline (post-correctness-fix, pre-S1/S2 exe): gens 20 pop 30 seeds 7-47, datasets rects/concave/rings x mode1 placements box/gravity/squeeze + mode0 gravity; overlap=0 on all rows. Headlines: gravity best (rects .880, concave .636, rings .530); squeeze 10-20x slower at equal-or-worse util
- S1: restore the incremental clipCache union read path (deepnest parity) - the cache was written but never read, so the union of ALL placed parts' NFPs was rebuilt from scratch for every part x rotation. Now a cached (source, rotation) entry seeds the Clipper op with the union over placed[0..index] and only newer parts are added; ALL valid rotation candidates' unions are cached after the thread join (duplicate-quantity parts + losing rotations seed later placements); cached Execute outputs are re-added as Subjects directly. Also normalize trial rotations at >=360 (float key 360 != 0 silently missed every rotation-keyed cache). Placements bit-identical; wall: rects -15%, concave -13%, rings -4%
- S2: scalar bbox scoring in the placement candidate loops - replace the per-candidate 8-point heap polygon + getPolygonBounds with plain min/max arithmetic (placeParts + compactPlacements), build the winning PlacementItem/union copy once after the scan, and drop the dead per-candidate hull/hullsheet stores (incl. a getHull(sheet) per squeeze candidate). Placements bit-identical across all modes/placements (dumpPlacements diff); squeeze ~-20% wall, box/gravity neutral (union rebuild dominates - S1's target)
- fix two NFP correctness bugs: (1) multi-loop concave NFPs were truncated to the largest loop, discarding real exclusion lobes - parts could be placed exactly on top of each other; now all loops are kept (extra CCW loops = forbiddenLobe children with outer winding, CW loops validated as genuine pockets vs deep-overlap sweep artifacts); (2) inner-IFP cache entries never set DbCacheKey.Type, colliding with outer pair keys (sheet and part sources both start at 0) and poisoning both caches - now Type=1. Adds env-gated debug tooling (NFP_VERIFY_PLACE, NFP_DUMP_PAIR)
- nfp_research: add nfp_bench self-measuring CLI (seeded rects/concave/rings datasets + file loader, util/overlap metrics, SVG dump, NFP probe modes) - every engine change is now a measured A/B at fixed seed
- nest-physics-research: keep only the experiments - revert the accidentally-bundled docs (they're on main now), drop + gitignore the stray err.txt/out.txt/out.svg, and add a 15% speed cap to the research loop (tighter AND fast)
- docs

## [Unreleased] - nfp_research branch
- **Tighter, correct packings**: fixed two engine correctness bugs (concave parts could be placed
  exactly on top of each other; an internal cache collision corrupted feasible regions). Same solve
  time now packs measurably denser (rects +2.7pp, concave +4.1pp utilization on the benchmark), and
  hole nesting actually fills holes.
- **Per-part Rotations**: the Geometry component gained an optional **Rotations** input — one value
  per part (0 = inherit the solver setting, N = only N orientations, 1 = fixed/no rotation), so
  rectangular and freeform parts can share one nest with different rotation rules. Works with both
  OpenNest2 and OpenNestCollision; both C ABIs gained a `part_rotations[]` argument (**breaking
  native signature change** for `nfp_nest` / `np_nest` — bindings like compas_nest must add the
  argument, NULL keeps old behavior).
- **New C API functions**: `nfp_pack` (simple row/grid layout, array or max-width wrapping — the
  compas_nest `pack()` semantics) and `nfp_offset_polygon` (Clipper2 grow/shrink) so thin bindings
  need no geometry code of their own.
- **Removed the unused managed C# solver** (~6,000 lines): every component already used the native
  engines; the leftover `Engine="cs"` switch and the dead JS-port code in the C++ engine are gone.
  The C# layer is now purely data preparation + thin P/Invoke bindings.

## [2.72.0.0] - 2026-06-08
- OpenNest2 + OpenNestCollision: Run is now a standard Grasshopper input (GH1 + GH2), replacing the on-canvas Run button; refresh docs/components example files (GH2 .ghz set) + component images

## [2.71.0.0] - 2026-06-08
- rewrite CHANGELOG entries as plain-language descriptions of what each release actually changed (from the diffs), not raw commit subjects

## [2.70.0.0] - 2026-06-08
- Expanded `CHANGELOG.md` from grouped summaries to one entry per released version (v2.41 through v2.69), generated from git history.

## [2.69.0.0] - 2026-06-08
- Added a `CHANGELOG.md` (backfilled from release history) to the repository.
- Publish CI now auto-maintains the changelog by prepending the commits made since the previous tag on every release, and enables GitHub auto-generated release notes on the Release page.

## [2.68.0.0] - 2026-06-08
- Reversed the previous split: stopped publishing the `OpenNest_GH2` package entirely because the Rhino 8 Grasshopper 2 SDK is a dead-end WIP; the main OpenNest package is now Grasshopper-2-free.
- Grasshopper 2 support is deferred to return later as a separate package built against the Rhino 9 SDK; CI no longer builds or pushes the GH2 packages.

## [2.67.0.0] - 2026-06-08
- Split the Grasshopper 2 plug-in out into its own separate `OpenNest_GH2` Yak package so that Grasshopper-1-only users no longer receive `opennest_gh2.rhp` and hit the `Grasshopper2` load error.
- Publish CI updated to build and push two packages (OpenNest and OpenNest_GH2) for Windows and macOS, with the GH2 build guarded so a pre-alpha SDK failure can't block the main release.

## [2.66.0.0] - 2026-06-08
- OpenNest1 (NFP nester): parts that don't fit on any sheet are now left at their original input position and orientation instead of being parked off-sheet.
- Such unplaced parts are now correctly reported with sheet id -1 (taken from the solver's actual placement) rather than guessed from bounding-box containment.
- Changed the OpenNest1 default number of rotations from 2 to 4 (both the GH1 and GH2 components).

## [2.65.0.0] - 2026-06-07
- README only: added a Python section pointing to the `compas_nest` COMPAS plugin (`pip install compas_nest`), which drives the same engines from Python and the Rhino 8 Script Editor.
- No engine or component code changes.

## [2.64.0.0] - 2026-06-07
- Documentation and icon assets only: swapped the Grasshopper 1 doc page screenshot for a new nesting image and updated the OpenNest icon artwork.
- No engine or component code changes.

## [2.63.0.0] - 2026-06-07
- Added Grasshopper 1 and Grasshopper 2 documentation pages (with screenshots and downloadable example zips) and re-added the standalone C++/C# example apps plus their CMake superbuild.
- Gave the Grasshopper 2 Surface component the same Offset clearance and Attributes ports as the main Geometry component.
- Fixed the Grasshopper 2 Unroll component: all inputs are now whole-tree so it runs once and stops reporting "No geometry" when a valid Brep was wired.

## [2.62.0.0] - 2026-06-07
- Grasshopper 2 plug-in now actually ships inside the OpenNest package: dual-target build (net7.0-windows + portable net7.0) co-located with the GH1 components and Rhino command, so one install delivers all three.
- Grasshopper 2 Geometry/Surface components gained an Offset clearance input and expandable Attributes ports; Unroll now unrolls text labels and accepts surfaces/extrusions/boxes with crash-hardening; Pack Objects became tree-based (one row per branch); removed the Bounding Box Edges component.
- Reorganized the example definitions folder (per-component subfolders, GH2 `.ghx`/`.ghz` files).

## [2.61.0.0] - 2026-06-07
- Fixed OpenNest1 mapping bug where separate part curves sitting inside one another were wrongly swallowed as holes and lost their placement; each input curve is now treated as its own no-hole part (holes come only from surface input).
- Fixed a per-part index corruption in `nest_geo` where every part group reused the first curve's source index, and removed the Tries input (now a fixed single run).
- Added automatic sheet-overflow: the sheet set is duplicated to the right (sized to part area) so parts that don't fit spill onto copies; added a Reset input to the Grasshopper 2 OpenNest1 component.

## [2.60.0.0] - 2026-06-07
- Fixed the Grasshopper 2 nest launch/publish path to route through Grasshopper's normal solution machinery (DelayedExpire) so the viewport result and any downstream previews actually rebuild when a solve finishes.
- Documentation: reorganized the runnable-example sections of the C++ and C# API pages into proper sections with copy-paste build-and-run commands.

## [2.59.0.0] - 2026-06-07
- Reworked the Grasshopper 2 nesting solver into a one-shot async flow: the Run button launches a background solve, returns immediately, animates a live tightening preview, then publishes the result and shows the placed parts in the viewport without baking.
- Grasshopper 2 Geometry component now supports per-part Copies (one value for all, or one per part) and draws its prepared part borders directly in the viewport.
- Added standalone C++ and C# console example apps plus a CI workflow that builds and runs them on Windows, macOS and Linux; linked them from the C++/C# API docs.

## [2.58.0.0] - 2026-06-07
- Grasshopper 2 port largely completed: added the remaining components (Geometry-from-Rhino, Simplify, Pack Objects, Inscribed Circle, Region Slits, Box Packing, PCA, Text, Transform Object, Rhino Objects, Unroll) and a shared `NestComponentBase` for the solver components plus their upgraders.
- Grasshopper 2 solver components gained live on-canvas solve feedback: a status line and Run/Stop on the component body, ESC/stop that keeps the best-so-far result, and an animated viewport preview during the solve.
- Documentation: home page now presents OpenNest as three routes (Grasshopper, Rhino command, Python), and the C++ API page added a "How a polygon crosses the boundary" section.

## [2.57.0.0] - 2026-06-07
- Grasshopper 2 Geometry/Sheets/Merge/sheet-surface inputs now accept whole data trees like GH1: a flat list treats each curve as a part with auto-detected holes, while a data tree treats each branch as one pre-grouped part or sheet.
- Grasshopper 2 Geometry now passes the Simplify value through verbatim (matching GH1) instead of computing a segment length, with the merge-near-colinear default restored.
- OpenNestCollision in GH2 now serializes the process-global native `nest_physics` solve with a static lock and single-threaded mode so two solves can't enter the engine at once.

## [2.56.0.0] - 2026-06-07
- Grasshopper 2 port: added the OpenNest1 component plus input/utility components (Merge, Sheets-from-surfaces, Bounding Box Edges, etc.) and more GH1-to-GH2 upgraders.
- Added downloadable GH2 example files (`.ghz`) for every component and expanded the Python API docs with three full worked examples (collision engine, NFP+GA, attributes that travel with the part).

## [2.55.0.0] - 2026-06-07
- Documentation: added a Python API page showing nesting via the `compas_nest` package (including the Rhino 8 Script Editor) and substantially rewrote/tightened the C++ and C# API pages.
- Grasshopper 2 port: added the OpenNest2 (NFP + genetic algorithm) component with its nine embedded options, GH1-to-GH2 upgraders, and a one-click batch converter for GH1 example files to GH2 `.ghz`.

## [2.54.0.0] - 2026-06-07
- Documentation: added a C++ API page (native C ABI for `nfp_nest` and `nest_physics`, calling convention and placement contract) and a C# API page (P/Invoke wrappers plus the `nest_rhino_lib`/`nest_lib` nesting library).
- Grasshopper 2 icons now render as crisp true-vector icons from embedded SVG at runtime, with embedded PNG fallbacks added for each component.

## [2.53.0.0] - 2026-06-07
- Added a standalone Rhino **OpenNest** command (no Grasshopper needed): pick sheets then one mixed selection of parts and markup, it classifies by geometry/containment, nests on a background thread, and bakes results into layers carrying each part's color/material/name/groups.
- Started the Grasshopper 2 (GH2) port: new `opennest_gh2` plug-in with Geometry, Sheets and OpenNestCollision components, runtime SVG-to-vector icons, and a fresh set of SVG component icons.
- Docs: added a "Nesting in Rhino" tutorial page (with example `.3dm` and step images) for the new command; CI now publishes a version-agnostic Yak package.

## [2.52.0.0] - 2026-06-06
- OpenNest1 component rewritten to run the no-fit-polygon solve on a background thread with a live per-generation viewport preview, so Rhino no longer freezes; Run is now a toggle (auto re-runs on input change) with instant Reset and multi-start Tries.
- Added an EngineGate that serializes solves sharing a non-reentrant native engine (one gate for `nfp_nest` used by OpenNest1/OpenNest2, one for `nest_physics` used by OpenNestCollision), so multiple nesting components in a document queue and run in order instead of colliding.
- OpenNest2 and OpenNestCollision gained a latched live mode with debounced auto-restart on input change and a cached last-result that re-emits on re-expire instead of blanking.

## [2.51.0.0] - 2026-06-06
- Reworked the PCA component to produce a true edge-aligned oriented bounding box: a minimum-area rectangle for flat/planar point sets and a minimum-volume box for solids (robust to symmetry, unlike the old covariance axes); updated its description and outputs accordingly.
- Added a new standalone, Rhino-free `opennest_console` demo tool that drives both nesting engines (`nest_physics` and `nfp_nest`) directly via their C ABIs, nests the 47 example shadoks polygons onto a 510×635 sheet, and writes colored SVG results.

## [2.50.0.0] - 2026-06-06
- Fixed macOS Choice dropdowns truncating labels (e.g. "Bottom-Left") by switching the menu from a WinForms `ContextMenuStrip` to a native `Eto.Forms` context menu, which sizes items to their text correctly on Mac.

## [2.49.0.0] - 2026-06-06
- Removed the native `minkowski` C++ engine entirely (DLL, CMake/CI build steps, Boost/Eigen dependency) and reimplemented the PCA oriented-bounding-box component in pure managed C# (3×3 covariance + Jacobi eigensolver), so it has no native dependency.
- Refined the macOS Choice dropdown sizing again (measure with the menu's font, pin each item's width so the Mac shim can't truncate).
- Documentation/CI: dropped all minkowski/Boost/Eigen references from the dev guide, credits, and macOS+Windows publish workflows.

## [2.48.0.0] - 2026-06-06
- Fixed the macOS dropdown menu truncating Choice option labels: menu items are now built with Grasshopper's own helper and the menu is forced wide enough to fit the longest label measured in the menu's real font.

## [2.47.0.0] - 2026-06-06
- Fixed macOS option value buttons protruding past the component body on narrow layouts (the label column now shrinks instead of overflowing) and reserved space for the dropdown caret so text no longer runs under it.
- Fixed Choice value buttons showing just "..." instead of the actual value on macOS by giving the text layout enough height for the line to fit.

## [2.46.0.0] - 2026-06-06
- Fixed the nest-options widget on macOS: the Run/Options/value button band no longer drifts off the component body (layout now anchored with integer pixel math instead of relying on platform font metrics).
- Replaced the Unicode glyph icons (play/stop/chevron/caret) with vector-drawn shapes and added manual vertical text centering, so buttons render consistently on macOS where the GDI+ shim substitutes fonts.

## [2.45.0.0] - 2026-06-06
- Documentation: rewrote the Build & Publish page into a full developer/contributor guide (prerequisites table, repository layout, per-engine CMake build commands for Windows/macOS, minkowski Boost/Eigen flags, and how to build the .NET plugin).

## [2.44.0.0] - 2026-06-06
- Re-tag of the previous version (no code changes).

## [2.43.0.0] - 2026-06-06
- Documentation: simplified the README engine blurb and rewrote the Credits section to attribute the work to Petras Vestartas.
- No functional code changes; Yak repackage only.

## [2.42.0.0] - 2026-06-06
- Documentation: trimmed the README (removed stray blank lines and softened the engine-description wording).
- No functional code changes; the plugin was only repackaged for Yak.

## [2.41.0.0] - 2026-06-06
- **Repository consolidation.** Brought the native C++ engines (`nfp_nest` and `nest_physics`), the Grasshopper plugin, the Rhino commands, the MkDocs documentation and the Windows→Yak publish CI into a single repository — the modern OpenNest baseline.

---

_History before v2.41.0.0 predates the repository consolidation and is not tracked here._

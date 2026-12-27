# Which solver and which settings

Call `inspect_parts` first for a file: it shows the parts, the unit and broken outlines before any time is spent.

## Solver

| solver | How it works | Use it for |
|---|---|---|
| `auto` | `nfp` first. If parts are left over or a second sheet is needed, `collision` gets the rest of the time and the better layout is kept | When in doubt |
| `nfp` | No-fit polygons and a genetic search. Parts never overlap | Most jobs, fixed angles, input order, parts that touch |
| `collision` | Lets parts overlap, then pushes them apart. Turns free parts to any angle | Curved or odd parts, tight single sheets, parts in holes |
| `constructive` | OpenNestConstructive. Places part after part, tries many orders | A few fixed angles, order of parts |

`compare_solvers` runs all of them on the same job and shows a table.

## Settings

- `spacing`: distance between parts. Laser: cut width plus a little, often 1 to 3 mm. Router: tool diameter plus 1 to 2 mm. 0 lets parts touch.
- `sheet_margin`: distance to the sheet edge. Empty = same as spacing. A sheet that is too small for it is not used, and `notes` says so.
- `rotations`: 0 = free, 1 = never turned (wood grain, brushed metal, printed film), 2 = 0 and 180 degrees, 4 = quarter turns. The limit holds
  exactly. A single part can have its own limit.
- Grain: let the grain of the sheet run along its width (x). `turn` every part that is drawn the other way by 90 degrees, and set
  `rotations` 2. Do not add sheet holes to force a direction.
- `input_order`: `off` (default): the solver chooses the order. `loose`: parts are placed in the order given, all copies of one part together;
  a later part may still fill a gap on an earlier sheet. `strict`: a part that does not fit on the current sheet goes to the next sheet, and no
  later part goes back. Loose needs more material than off, strict the most. `nfp` and `constructive`.
- `use_holes`: false keeps the holes of parts empty.
- `seed`: another number gives another layout, for one more try with the same settings.
- `time_limit`: 10 to 20 seconds for a first look, 60 to 300 for material that matters. Many parts with many points need more.
  With equal sheets that hold up to about 13 parts each, most of it goes to a search which parts share a sheet (`rotations` 0 gains most).
- Sheets: leave out `count` for as many as the parts need, or give the number in stock. The solver uses as few as it can and fills them in the
  order given. Put a leftover first, with `count` 1, to use it up.

## Cut shared edges once

`cut_shared_once` with `spacing` 0: parts touch, and an edge of two parts is cut once. It saves the most with straight parts of similar
size, solver `nfp` and `rotations` 4; round parts save almost nothing. The answer says how much length and how many starts are saved.
Use it only if the user agrees with this:

- The cut width (kerf) cannot be compensated on a shared edge. Each of the two parts loses half of it. For exact sizes use a spacing.
- A part can move once it is cut loose, and its neighbour is then cut wrong. Use tabs, or hold the sheet down.

The `.dxf` and `.svg` have all cuts on layer `CUT_LINES`, every line once. Write a `.json` as well: it has the single parts for `validate_layout`.

## Labels

`labels` writes the names or numbers on the nested parts, as single lines for engraving on layer `LABELS`. `numbers` are those of the
placements: part.copy. In the picture and the `.pb` they are larger, to be read on a screen. `no_label` names the parts without room.

## Files to look at and to cut

An `.svg` named in `output_files` is the drawing to cut, as the `.dxf` is. With a `.pb` and no `.svg` named, an `.svg` of the same name is written
beside it: a picture for the browser, solid black parts, all sheets. `svg_style` `picture` or `cut` makes every `.svg` one or the other. Tell the user
which one it is.

## Units

One unit per job: `units`, or the unit of the file. A file in another unit is converted. If a DXF names no unit or a wrong one
(a part 25.4 times too large or small), set `file_options.units`.

## When parts are left out

`not_placed` says why. Too large: larger sheet, smaller margin, more rotations. No room: leave out `count`. Little time for many parts: raise `time_limit`.

## Before cutting

`check` is made without the solver. Do not cut a layout whose `check.ok` is false. Arcs become short lines; the spacing takes that into account.

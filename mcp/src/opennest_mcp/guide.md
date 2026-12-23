# Which solver and which settings

Call `inspect_parts` first for a file: it shows the parts, the unit and broken outlines before any time is spent.

## Solver

| solver | How it works | Use it for |
|---|---|---|
| `auto` | `nfp` first. If parts are left over or a second sheet is needed, `collision` gets the rest of the time and the better layout is kept | When in doubt |
| `nfp` | No-fit polygons and a genetic search. Parts never overlap | Most jobs, fixed angles, input order, parts that touch |
| `collision` | Lets parts overlap, then pushes them apart. Turns free parts to any angle | Curved or odd parts, tight single sheets, parts in holes |
| `constructive` | Places part after part, tries many orders | Equal rectangular sheets, a few fixed angles |

`compare_solvers` runs all of them on the same job and shows a table.

## Settings

- `spacing`: distance between parts. Laser: cut width plus a little, often 1 to 3 mm. Router: tool diameter plus 1 to 2 mm. 0 lets parts touch.
- `sheet_margin`: distance to the sheet edge. Empty = same as spacing.
- `rotations`: 0 = free, 1 = never turned (wood grain, brushed metal, printed film), 2 = 0 and 180 degrees, 4 = quarter turns. The limit holds
  exactly. A single part can have its own limit.
- Grain: let the grain of the sheet run along its width (x). `turn` every part that is drawn the other way by 90 degrees, and set
  `rotations` 2. Do not add sheet holes to force a direction.
- `input_order`: parts are placed in the order given, all copies of one part together. A later part may still fill a gap on an earlier sheet.
  Usually needs more material. Only `nfp`.
- `time_limit`: 10 to 20 seconds for a first look, 60 to 300 for material that matters. Many parts with many points need more.
- Sheets: give as many as are in stock. The solver uses as few as it can.

## Units

One unit per job: `units`, or the unit of the file. A file in another unit is converted. If a DXF names no unit or a wrong one
(a part 25.4 times too large or small), set `file_options.units`.

## When parts are left out

`not_placed` says why. Too large: larger sheet, smaller margin, more rotations. No room: more sheets. Little time for many parts: raise `time_limit`.

## Before cutting

`check` is made without the solver. Do not cut a layout whose `check.ok` is false. Arcs become short lines; the spacing takes that into account.

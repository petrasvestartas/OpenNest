# Rhino command

Type `OpenNest` in Rhino. Pick the sheets, press Enter (or only Enter, then type width and height of a sheet), pick the parts with everything on them, press Enter.

<figure class="shot pair" markdown>
[![Screenshot of Rhino: the command with its options, 50 parts being picked](img/command_pick.webp)](img/command_pick.webp){ target=_blank }
[![Screenshot of Rhino: the result on one sheet, with Labels and Rest on, baked as black hatches](img/command_result.webp)](img/command_result.webp){ target=_blank }
</figure>

**InputOrder** Loose, **Labels** and **Rest** on. The command draws outlines; the black is a hatch.

- Click the options in the command line before you pick the parts. **Engine** chooses the solver: OpenNest, Collision or Constructive. See [Which solver?](../components/which_solver.md)
- ESC stops and keeps the best layout so far. One Undo removes the whole nest.
- The command line shows how full every sheet is, as in [Nest Report](../components/nest_report.md).
- It also says what would go wrong when the nest is cut, as in [Check](../components/check.md).

## What you can pick

| You pick | You get |
| --- | --- |
| Planar surface, SubD or extrusion | A part. Its trimmed inner loops are holes. |
| Closed solid that is a flat plate | A part, laid flat. Equal plates are copies, every thickness gets its own sheets. See [Geometry (Solids)](../components/geometry_solids.md). |
| Polysurface, for example a paper model, with **Unroll** on | Parts laid flat with the curves and text on them, as with [Unroll](../components/unroll.md). Fold lines are drawn. |
| Closed curve | A part without holes |
| Anything inside a part: curves, text, hatches, points | Moves with the part |

Anything else, such as solids with pockets, meshes or loose lines: run `OpenNestPrepare` first, see [Prepare](../components/prepare.md).

Sheets are picked first. A sheet given by its size is placed below everything in the file. The holes of a sheet surface stay empty. If the parts do not fit, more sheets are added on the right; with Collision not when **Fit** is OneSheet.

## Options

The values stay for the Rhino session. Lengths are in model units.

| Option | Default | Description |
| --- | --- | --- |
| **Rotations** | 0 | 0 = free. n = every part only turns by steps of 360/n degrees: 1 = not turned, 2 = half turns, 4 = quarter turns. |
| **Spacing** | 0 | Gap between parts. |
| **Margin** | -1 | Distance to the sheet edge. -1 = the same as **Spacing**, 0 = parts may touch the edge. |
| **ElementHoles** | Fill | Small parts go into the holes of larger ones. Off = holes stay empty. |
| **Seed** | 30 | Collision and Constructive: 100. Another number gives another layout, the same number the same one. |
| **FewerSheets** | Yes | With few parts per sheet: a search after the solve tries which parts share a sheet. About 30 seconds more, at most 90. |
| **Kerf** | 0 | Full width of the cut. The gap is then at least that wide. See [Kerf](../components/sheets_and_clearance.md#kerf). |
| **Grain** | Off | On: parts lie along the grain of the sheets, **Rotations** does not count. **PartGrain** and **SheetGrain**: directions as drawn, in degrees from X. **NotOpposite**: no half turns. See [Grain](../components/sheets_and_clearance.md#grain). |
| **Labels** | Off | On: the name or number of the part on every part. |
| **Rest** | Off | On: what is left of every sheet is drawn, for the next job. |
| **LaserLayers** | Off | On: one layer to cut, one to engrave. See [Layers for a laser](#layers-for-a-laser). |
| **ReplaceLast** | Off | On: the new result takes the place of the last one. Your own objects and `opennest_rest` stay. |
| **Unroll** | Off | NotPlates: polysurfaces that are no flat plates are laid flat. All: also solids that could be plates, such as a closed box. |

### OpenNest

| Option | Default | Description |
| --- | --- | --- |
| **Placement** | Gravity | How parts are pulled together: Box (smallest rectangle), Gravity (to one side), Squeeze (smallest convex hull), BottomLeft (left, then low). |
| **Iterations** | 10 | More = tighter and slower. |
| **Population** | 10 | Layouts tried in each iteration. |
| **Mutation** | 10 | Chance of a change, in percent. |
| **AllRotations** | Yes | Compare up to 12 angles at every placement; with **Rotations** n only those n. |
| **InputOrder** | Off | Loose or Strict: keep the order in which you picked the parts. See [Nest in a given order](../components/fixed_order.md). |
| **AnySheetOrder** | No | Yes: the largest sheets first are tried as well. |

### Collision

| Option | Default | Description |
| --- | --- | --- |
| **Iterations** | 4000 | More = tighter and slower. |
| **Starts** | 1 | Number of seeds to run; the best layout is kept. |
| **Poles** | 48 | Circles per part that measure the overlap. More describe thin parts better. |
| **ElementHoles** | Fill | Also FillFirst: holes are filled before the sheet. |
| **Compact** | BottomLeft | Last push together: Off, BottomLeft or Multi. |
| **Fit** | AllParts | AllParts: as many sheets as needed. OneSheet: one full sheet, the other parts beside it. GlobalBinPack, GroupAndFill: see [Fit](../components/sheets_and_clearance.md#fit). |

### Constructive

| Option | Default | Description |
| --- | --- | --- |
| **Seconds** | 10 | Time to search; all of it is used. **FewerSheets** comes on top with 10, any other time holds for both. A search for exact rows may add as much again. |
| **ExtraAngles** | Yes | Only with **Rotations** 0, which means steps of 45 degrees here: also line up tilted parts, and tilt a part that fits in no other way. |
| **LayoutSearch** | Yes | Improve the best layout for most of the time. No: only build new ones. |
| **InputOrder** | Off | As for OpenNest. |
| **Threads** | 2 | Processor threads that search at the same time. |
| **Mirror** | No | Yes: parts may be turned over. Only for material with two equal sides. |

## Layers of the result

| Layer | Contents |
| --- | --- |
| `opennest_sheets` | Used sheets |
| `opennest_outlines` | Parts with their holes |
| `opennest_attributes` | What lies on the parts |
| `opennest_labels` | With **Labels** on: the name of the part, or its number, from 1 in the order picked. See [Label](../components/label.md). |
| `opennest_rest` | With **Rest** on: what is left of every sheet. Pick it as a sheet in the next job, and delete it once it is cut. See [Offcuts first](../components/offcuts.md). |

Outlines and attributes get a sublayer for every layer of yours, with its name and colour. Every placed part is a group.

### Layers for a laser

With **LaserLayers** on, two layers replace `opennest_outlines`, `opennest_attributes` and `opennest_labels`. Curves in a part on the layer of its outline are cut, everything else in the part is engraved.

| Layer | Contents |
| --- | --- |
| `opennest_cut` | Outlines, holes, and curves in a part on the layer of its outline, such as slits |
| `opennest_engrave` | Curves on other layers, text, hatches, points, labels and fold lines |

With a **Kerf**, `opennest_cut` holds the tool path, half a kerf outside the parts and inside their holes; engravings stay. The laser software must not compensate a second time: set its kerf offset to 0.

Objects take the colour of these layers. The sheets stay on `opennest_sheets`, labels on solids in the model on `opennest_labels`.

## Good to know

- **Rotations** and **PartGrain** hold for all parts. For different ones use [Geometry](../components/geometry.md) in Grasshopper.
- Sheets on the layer `opennest_rest` are used once and before the others, also with **Fit** OneSheet.
- **Grain** does not count for parts taken from solids or laid flat: their direction is not known.
- Open curves, text and points that lie in no part stay selected.

<div class="files" markdown>

<b>Example</b> [Rhino model](files/OpenNest_Rhino.3dm){ title="OpenNest_Rhino.3dm" }

</div>

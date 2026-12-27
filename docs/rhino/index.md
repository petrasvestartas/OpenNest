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

Anything else, such as solids with pockets, meshes or loose lines: run `OpenNestPrepare` first, see [Prepare](../components/prepare.md).

| You pick | You get |
| --- | --- |
| Planar surface, SubD or extrusion | A part. Its trimmed inner loops are holes. |
| Closed solid that is a flat plate | A part, laid flat. Equal plates are copies, every thickness gets its own sheets. See [Geometry (Solids)](../components/geometry_solids.md). |
| Polysurface, for example a paper model, with **Unroll** on | Parts laid flat with the curves and text on them, as with [Unroll](../components/unroll.md). Fold lines are drawn. |
| Closed curve | A part without holes |
| Anything inside a part: curves, text, hatches, points | Moves with the part |

Sheets are picked first. A sheet given by its size is placed below everything in the file. The holes of a sheet surface stay empty. If the parts do not fit, more sheets are added on the right; with Collision not when **Fit** is OneSheet.

## Options

The values stay for the Rhino session. These options work with every engine:

| Option | Default | Description |
| --- | --- | --- |
| **Labels** | Off | On: the name or number of the part on every part. |
| **Rest** | Off | On: what is left of every sheet is drawn, for the next job. |
| **FewerSheets** | Yes | For equal sheets that hold up to about 13 parts each, or 30 without waste: a search after the solve tries which parts share a sheet. About 30 seconds more, at most 90. |
| **LaserLayers** | Off | On: the result lies on two layers, one to cut and one to engrave. See [Layers for a laser](#layers-for-a-laser). |
| **Kerf** | 0 | Full width of the cut (model units). **Spacing** is then at least the kerf, **Margin** at least half of it. With **LaserLayers** the cut layer holds the tool path. See [Kerf](../components/sheets_and_clearance.md#kerf). |
| **Grain** | Off | On: all parts lie with their grain along that of the sheets. **PartGrain** and **SheetGrain** are the directions as drawn, in degrees from X; **NotOpposite** forbids half turns. **Rotations** does not count then. See [Grain](../components/sheets_and_clearance.md#grain). |
| **ReplaceLast** | Off | On: the objects of the last result are removed when the new one is drawn. Your own objects, copies you made, `opennest_rest` and what you picked for this run stay. |
| **Unroll** | Off | NotPlates: polysurfaces that are not flat plates of one thickness are laid flat. All: also solids that could be plates, such as a closed box. |

### NFP, the engine of OpenNest2

| Option | Default | Description |
| --- | --- | --- |
| **Rotations** | 0 | 0 = any angle the solver finds. n = every part only turns by steps of 360/n degrees: 1 = not turned, 2 = along the grain, 4 = quarter turns. For a limit per part use the Grasshopper component [Geometry](../components/geometry.md). |
| **Placement** | Gravity | How parts are pulled together. Box: smallest bounding rectangle. Gravity: compact towards one side. Squeeze: smallest convex hull. BottomLeft: every part as far left as possible, then as low as possible. |
| **Spacing** | 0 | Gap kept between placed parts (model units). |
| **Margin** | -1 | Distance to the sheet edge (model units). -1 = the same as **Spacing**, 0 = parts may touch the edge. |
| **Seed** | 30 | Random seed (same seed = same result). |
| **Iterations** | 10 | GA generations to evolve — the result tightens each generation. |
| **Mutation** | 10 | GA mutation rate. |
| **Population** | 10 | GA population size. |
| **AllRotations** | Yes | Compare up to 12 angles at every placement; with **Rotations** n only those n. |
| **InputOrder** | Off | Off / Loose / Strict: whether the parts keep the order in which you picked them. See [Nest in a given order](../components/fixed_order.md). |
| **AnySheetOrder** | No | Yes: the largest sheets first are tried as well. |
| **ElementHoles** | Fill | Nest smaller parts **into** larger parts' holes (Off / Fill). |

### Collision

| Option | Default | Description |
| --- | --- | --- |
| **Rotations** | 0 | 0 = any angle. n = every part only turns by steps of 360/n degrees, 1 = not turned. |
| **Spacing** | 0 | Gap kept between placed parts (model units). The same value as for NFP. |
| **Margin** | -1 | Distance to the sheet edge (model units). -1 = the same as **Spacing**, 0 = parts may touch the edge. The same value as for NFP. |
| **Seed** | 100 | Random seed; change it if a run spills to a second sheet. |
| **Starts** | 1 | Multi‑start: run this many seeds and keep the densest. |
| **Iterations** | 4000 | Relaxation rounds; higher packs tighter but is slower. |
| **Poles** | 48 | Inscribed circles per part for collision tests; more = cleaner pack, slower. |
| **ElementHoles** | Fill | Nest small parts into larger parts' holes (Off / Fill / FillFirst). |
| **Compact** | BottomLeft | Post‑pack tightening slide (Off / BottomLeft / Multi). |
| **Fit** | AllParts | AllParts = use as many sheets as needed; OneSheet = fill a single sheet (overflow placed outside); GlobalBinPack and GroupAndFill: see [Fit](../components/sheets_and_clearance.md#fit). |

### Constructive

| Option | Default | Description |
| --- | --- | --- |
| **Rotations** | 0 | 0 = steps of 45 degrees and **ExtraAngles**. n = every part only turns by steps of 360/n degrees, 1 = not turned. |
| **ExtraAngles** | Yes | Also line up parts drawn tilted, and tilt a part that fits the sheet in no other way. Only with **Rotations** 0. |
| **Spacing** | 0 | Gap kept between placed parts (model units). The same value as for NFP. |
| **Margin** | -1 | Distance to the sheet edge (model units). -1 = the same as **Spacing**, 0 = parts may touch the edge. The same value as for NFP. |
| **Seed** | 100 | Another number gives another layout. |
| **Seconds** | 10 | Time the solver may use; it uses all of it. With 10, the search of **FewerSheets** comes on top; any other time holds for both. On some jobs a search for exact rows comes on top, at most as long again. |
| **LayoutSearch** | Yes | Improve the best layout for most of the time. No: only build new layouts. |
| **InputOrder** | Off | Off / Loose / Strict: whether the parts keep the order in which you picked them. See [Nest in a given order](../components/fixed_order.md). |
| **Threads** | 2 | Processor threads that search at the same time. |
| **ElementHoles** | Fill | Nest smaller parts into larger parts' holes (Off / Fill). |
| **Mirror** | No | Yes: parts may also be turned over. Only for material with two equal sides. |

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

- Every vertex is kept and curved edges are divided finely, so placed parts do not overlap their neighbours.
- **Rotations** and **PartGrain** are one value for all parts. For different ones use [Geometry](../components/geometry.md) in Grasshopper.
- Sheets on the layer `opennest_rest` are used once and before the others, also with **Fit** OneSheet.
- **Grain** does not count for parts taken from solids or laid flat by **Unroll**: their direction is not known. The command line says so.
- Open curves, text and points that lie in no part are counted in the command line and stay selected.
- Parts without room for a label are listed in the command line.

<div class="files" markdown>

<b>Example</b> [Rhino model](files/OpenNest_Rhino.3dm){ title="OpenNest_Rhino.3dm" }

</div>

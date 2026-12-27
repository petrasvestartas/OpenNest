# OpenNestCollision

Lets the parts overlap, then pushes them apart while the sheet gets narrower.

--8<-- "player_opennest_collision.html"

=== "Grasshopper 1"

    <figure class="shot pair" markdown>
    [![Screenshot of Grasshopper 1: definition with OpenNestCollision](img/opennest_collision/capture_gh1_canvas.webp)](img/opennest_collision/capture_gh1_canvas.webp){ target=_blank }
    [![Screenshot of Rhino: the result, baked as black hatches](img/opennest_collision/capture_gh1_rhino.webp)](img/opennest_collision/capture_gh1_rhino.webp){ target=_blank }
    </figure>

=== "Grasshopper 2"

    <figure class="shot pair" markdown>
    [![Screenshot of Grasshopper 2: definition with OpenNestCollision](img/opennest_collision/capture_gh2_canvas.webp)](img/opennest_collision/capture_gh2_canvas.webp){ target=_blank }
    [![Screenshot of Rhino: the result, baked as black hatches](img/opennest_collision/capture_gh2_rhino.webp)](img/opennest_collision/capture_gh2_rhino.webp){ target=_blank }
    </figure>

**Good for** curved parts at any angle, one full sheet or a long strip. For rectangles use [OpenNest2](opennest2.md).

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Sheets** | Generic | tree | From a [Sheets](sheets.md) component. Batches: see [Batches](sheets_and_clearance.md#batches). |
| **Geometry** | Generic | tree | From a [Geometry](geometry.md) component. |
| **Options** | Text | list | Optional: from [NestOptions](nest_options.md). Wins over the same option on the component. |
| **Iterations** | Integer | item | Rounds. 500 for a rough look, 4000 for a tight layout. _Default: 4000._ |
| **Run** | Boolean | item | True nests, and again when an input changes. False clears the result. ESC stops and keeps the best layout. _Default: false._ |

## Outputs

With **Batch** on and several geometry branches, the first index of every path is the batch.

| Parameter | Type | Description |
| --- | --- | --- |
| **Sheets** | Curve | Outlines of the sheets. |
| **Borders** | Curve | Outlines of the placed parts; in Grasshopper 1 enlarged by the **Offset** of Geometry. |
| **All Geo** (All Geometry) | Geometry | All placed geometry. |
| **Transforms** | Transform | Moves and turns each part to its place. |
| **Sheet Id** | Integer | Sheet of each part, `-1` if it did not fit. |
| **Sheet Txt** | Curve | Sheet numbers as curves. |
| **Attributes** | Geometry | Attributes, moved with their parts. |

## Options

In Grasshopper 1 on the component, in Grasshopper 2 in its input panel.

| Option | Default | Description |
| --- | --- | --- |
| **Rotations** | 3600 | Number of start angles; parts end at any angle. 1 = parts are not turned. A part's own **Rotations** value wins: see [Rotation limits](geometry_srf.md#rotation-limits-per-group). |
| **Seed** | 100 | Another number, another layout: try it when a few parts need one more sheet. Same number, same layout, with any number of processor cores. |
| **Starts** | 1 | Runs this many seeds (1 to 64), keeps the best. |
| **Element Holes** | Fill | Fill: small parts go into holes after nesting. Fill First: before. Sheet holes always stay empty. |
| **Poles** | 48 | Circles per part (4 to 64). Fewer is faster and can pack looser. |
| **Compact** | Bottom-Left | Final slide: left and down, from several sides (Multi), or none (Off). |
| **Fit** | All parts (fewest sheets) | One sheet as full as possible, or all parts, in [three ways](sheets_and_clearance.md#fit). |
| **Batch** | On | On: every Geometry branch gets its own sheets. Off: all together. See [Batches](sheets_and_clearance.md#batches). |
| **Sheet Font** | `MecSoft_Font-1 1` | Font and size of the [sheet numbers](sheets_and_clearance.md#sheet-numbers). |
| **Fewer Sheets** | On | On: for equal sheets that hold up to about 13 parts each, or 30 without waste, a search after the solve tries which parts share a sheet, turned to any angle. About 30 seconds more, at most 90. |
| **Kerf** | 0 | Full width of the cut (model units). The parts keep at least this distance, and half of it from the sheet edge. See [Kerf](sheets_and_clearance.md#kerf). |

## Good to know

- **Error, pairs of parts overlap:** do not cut this layout. Let it finish, raise **Iterations**, or use [OpenNest2](opennest2.md).
- **Warning, parts did not fit:** they lie to the right of the sheets with **Sheet Id** `-1`. Add sheets.
- Small gaps stay between parts, so [Cut Lines](cut_lines.md#which-solver) saves less.
- It cannot keep a [given order](fixed_order.md).
- **All parts almost fit one sheet:** set **Iterations** to 10000, **Poles** to 16 and **Starts** to 3, as in the larger example. It stops at the first single sheet.

## How it works

--8<-- "solver_circles.html"

Two parts that stay stuck count more and more, until one of them moves elsewhere.

--8<-- "solver_squeeze.html"

In the end every pair is checked with its exact outlines. The method comes from the research project sparrow, see [Credits](../references.md).

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/opennest_collision/small_opennestcollision.ghx){ title="small_opennestcollision.ghx" } [Grasshopper 2](files/examples_gh2/opennest_collision/small_opennestcollision.ghz){ title="small_opennestcollision.ghz" }

<b>Larger example</b> [Grasshopper 1](files/opennest_collision/opennestcollision.ghx){ title="opennestcollision.ghx" } [Grasshopper 2](files/examples_gh2/opennest_collision/opennest_collision.ghz){ title="opennest_collision.ghz" }

</div>

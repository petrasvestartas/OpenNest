# OpenNestCollision

Lets the parts overlap, then pushes them apart while the sheet gets narrower.

## How it works

--8<-- "solver_circles.html"

Two parts that stay stuck count more and more, until one of them moves elsewhere.

--8<-- "solver_squeeze.html"

## Try it

--8<-- "solver_live_collision.html"

**Good for**

- curved parts that may turn to any angle
- one full sheet or a long strip
- layouts that no order of placing would find

**Less good for**

- parts that share an edge: small gaps stay, see [Cut Lines](cut_lines.md#which-solver)
- rectangles: use [OpenNest2](opennest2.md)
- a fixed order: not possible

??? note "Details"
    - **Overlap:** crossing circles are counted by depth and size. Whether parts really touch is checked with their exact outlines.
    - **A round:** each overlapping part tries 50 places anywhere and 25 near its own. The best three are refined.
    - **Pressing:** the strip gets 0.1 % shorter after every success. If it fails for long, two large parts swap places.
    - **The end:** parts slide into the corner (**Compact**), small parts fill holes, and every pair is checked once more.
    - **Several cores** try variants of each round, so another number of cores gives another layout from the same seed.
    - **Source:** the method comes from the research project sparrow, see [Credits](../references.md).

## Options

In Grasshopper 1 on the component, in Grasshopper 2 in its input panel.

| Option | Default | Description |
| --- | --- | --- |
| **Rotations** | 3600 | Number of start angles; parts end at any angle. A part's own **Rotations** value wins: see [Rotation limits](geometry_srf.md#rotation-limits-per-group). |
| **Seed** | 100 | Another number, another layout: try it when a few parts need one more sheet. Same number, same layout only with the same number of processor cores. |
| **Starts** | 1 | Runs this many seeds (1 to 64), keeps the best. |
| **Element Holes** | Fill | Fill: small parts go into holes after nesting. Fill First: before. Sheet holes always stay empty. |
| **Poles** | 48 | Circles per part (4 to 64). Fewer is faster and can pack looser. |
| **Compact** | Bottom-Left | Final slide: left and down, from several sides (Multi), or none (Off). |
| **Fit** | All parts (fewest sheets) | One sheet as full as possible, or all parts, in [three ways](sheets_and_clearance.md#fit). |
| **Batch** | On | On: every Geometry branch gets its own sheets. Off: all together. See [Batches](sheets_and_clearance.md#batches). |
| **Sheet Font** | `MecSoft_Font-1 1` | Font and size of the [sheet numbers](sheets_and_clearance.md#sheet-numbers). |

--8<-- "fit_modes.html"

## Example

--8<-- "player_opennest_collision.html"

**Files to download:**

- [⬇ opennestcollision.ghx](files/opennest_collision/opennestcollision.ghx) (Grasshopper 1)
- [⬇ opennest_collsions.ghz](files/examples_gh2/opennest_collision/opennest_collsions.ghz) (Grasshopper 2)

<figure class="shot" markdown>
[![Rhino with nested curved parts on the left and the OpenNestCollision definition in Grasshopper 1 on the right](img/opennest_collision/workspace.webp)](img/opennest_collision/workspace.webp){ target=_blank }
<figcaption markdown>The whole workspace: the nested sheets in Rhino, the definition in Grasshopper. Click a picture to see it in full size.</figcaption>
</figure>

=== "Grasshopper 1"

    <figure class="shot" markdown>
    [![Grasshopper 1 definition with Sheets, Geometry and OpenNestCollision](img/opennest_collision/opennestcollision_canvas.webp)](img/opennest_collision/opennestcollision_canvas.webp){ target=_blank }
    <figcaption markdown>The definition is the same as for OpenNest2, only the solver differs. **Iterations** is 10000.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![48 curved parts nested tightly on two sheets](img/opennest_collision/opennestcollision_rhino.webp)](img/opennest_collision/opennestcollision_rhino.webp){ target=_blank }
    <figcaption markdown>48 curved parts. They turn to any angle and lie inside each other's curves. No **Offset** is set, so the parts nearly touch.</figcaption>
    </figure>

=== "Grasshopper 2"

    <figure class="shot" markdown>
    [![Grasshopper 2 definition with Sheets, Geometry and OpenNestCollision](img/opennest_collision/gh2_opennest_collsions_canvas.webp)](img/opennest_collision/gh2_opennest_collsions_canvas.webp){ target=_blank }
    <figcaption markdown>The same parts in Grasshopper 2, with the default options.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![48 curved parts nested tightly on two sheets](img/opennest_collision/gh2_opennest_collsions_rhino.webp)](img/opennest_collision/gh2_opennest_collsions_rhino.webp){ target=_blank }
    <figcaption markdown>The first sheet is full, the rest of the parts are on the second one.</figcaption>
    </figure>

## Messages

- **Error, pairs of parts overlap:** do not cut this layout. Let it finish, raise **Iterations**, or use [OpenNest2](opennest2.md).
- **Warning, parts did not fit:** they lie to the right of the sheets with **Sheet Id** `-1`. Add sheets.
- **Remark, every part is a rectangle:** use [OpenNest2](opennest2.md).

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
| **Borders** | Curve | Outlines of the placed parts. |
| **All Geo** (All Geometry) | Geometry | All placed geometry. |
| **Transforms** | Transform | Moves and turns each part to its place. |
| **Sheet Id** | Integer | Sheet of each part, `-1` if it did not fit. |
| **Sheet Txt** | Curve | Sheet numbers as curves. |
| **Attributes** | Geometry | Attributes, moved with their parts. |

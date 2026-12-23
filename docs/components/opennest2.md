# OpenNest2

Places the parts one after another, tries many orders and keeps the best layout.

## How it works

--8<-- "solver_nofit.html"

Parts are never pushed into each other: each one goes to a place where it just touches.

--8<-- "solver_steps.html"

The first parts take the best places, so the order matters. The solver breeds better orders.

--8<-- "solver_generations.html"

## Try it

--8<-- "solver_live_opennest2.html"

**Good for**

- parts that touch along straight edges
- sheets of any shape and size
- rectangles: they have their own fast packer

**Less good for**

- parts that need odd angles to fit
- outlines with hundreds of points: use **Simplify** on [Geometry](geometry.md)
- the very last percent of material: compare the [other solvers](which_solver.md)

??? note "Details"
    - **No-fit polygon:** the path of a point of the part while the part slides around another one. It is stored and used again.
    - **Score:** Gravity counts twice the width of the layout plus its height, Box the area of the rectangle around it, Squeeze the area
      inside a rubber band around it. If two places are almost equal, the one with the longer contact wins.
    - **Next generation:** the best layout stays. The others are made from two good orders, with small random changes. Fewer sheets
      always count most. The search ends early after 30 generations without a better layout.
    - **Angles:** up to 12 per part: the angle of the current order, those that line up its longest edge or smallest rectangle, and even steps.
      Parts with an own **Rotations** value only use even steps, up to 8 at once.
    - **Source:** the method comes from SVGnest and Deepnest, see [Credits](../references.md).

## Options

In Grasshopper 1 on the component, in Grasshopper 2 in its input panel.

| Option | Default | Description |
| --- | --- | --- |
| **Rotations** | 4 | Even steps of 360°/n (1 to 3600). More is slower and not always tighter. 1 does **not** keep a part as drawn: the solver also lines up edges. A part's own **Rotations** value wins: see [Rotation limits](geometry_srf.md#rotation-limits-per-group). |
| **Packing** | Gravity | Box: compact block. Gravity: short layout. Squeeze: round heap. Bottom Left: left first, then low. |
| **Seed** | 30 | Another number, another layout. Same number, same layout. |
| **Mutation** | 10 | Chance of a change in the order or an angle, in percent. |
| **Population** | 10 | Layouts per generation. More is slower. |
| **All Rotations** | On | On: compares several angles at every placement. Off: takes the first that fits; faster, looser. |
| **Element Holes** | Fill | Fill: small parts go into the holes of larger ones. |
| **Batch** | On | On: every Geometry branch gets its own sheets. Off: all together. See [Batches](sheets_and_clearance.md#batches). |
| **Sheet Font** | `MecSoft_Font-1 1` | Font and size of the [sheet numbers](sheets_and_clearance.md#sheet-numbers). |
| **Input Order** | Off | On: places the parts in the order you supply them; later ones may still fill gaps on earlier sheets. Usually looser. See [Fixed order](fixed_order.md). |

## Example

--8<-- "player_opennest2.html"

**Files to download:**

- [⬇ opennest2.ghx](files/opennest2/opennest2.ghx) (Grasshopper 1)
- [⬇ order_of_parts.ghx](files/opennest2/order_of_parts.ghx) (Grasshopper 1), explained in [Keep Order and Input Order](sheets_and_clearance.md#keep-order-and-input-order)
- [⬇ opennest2.ghz](files/examples_gh2/opennest2/opennest2.ghz) (Grasshopper 2)

<figure class="shot" markdown>
[![Rhino with one nested sheet on the left and the OpenNest2 definition in Grasshopper 1 on the right](img/opennest2/workspace.webp)](img/opennest2/workspace.webp){ target=_blank }
<figcaption markdown>The whole workspace: the nested sheet in Rhino, the definition in Grasshopper. Click a picture to see it in full size.</figcaption>
</figure>

=== "Grasshopper 1"

    <figure class="shot" markdown>
    [![Grasshopper 1 definition with Sheets, Geometry and OpenNest2](img/opennest2/opennest2_canvas.webp)](img/opennest2/opennest2_canvas.webp){ target=_blank }
    <figcaption markdown>[Sheets](sheets.md) and [Geometry](geometry.md) feed the solver. The panels give every part its own number of **Copies** and its own **Rotations** limit.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![80 parts nested on one sheet](img/opennest2/opennest2_rhino.webp)](img/opennest2/opennest2_rhino.webp){ target=_blank }
    <figcaption markdown>80 parts on one sheet. Small parts also fill the hole of the frame. No **Offset** is set, so the parts touch.</figcaption>
    </figure>

=== "Grasshopper 2"

    <figure class="shot" markdown>
    [![Grasshopper 2 definition with Sheets, Geometry and OpenNest2](img/opennest2/gh2_opennest2_canvas.webp)](img/opennest2/gh2_opennest2_canvas.webp){ target=_blank }
    <figcaption markdown>The same parts in Grasshopper 2. The sliders set **Copies**; the last one sets **Offset** to 10.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![Parts nested on two sheets with gaps between them](img/opennest2/gh2_opennest2_rhino.webp)](img/opennest2/gh2_opennest2_rhino.webp){ target=_blank }
    <figcaption markdown>The last few parts need a second sheet. With **Offset** 10 on Geometry, the parts are at least 20 apart.</figcaption>
    </figure>

!!! tip "A part longer than the sheet"
    Leave its **Rotations** empty (Grasshopper 1) or 0 (Grasshopper 2): see [Parts longer than the sheet](long_parts.md).

--8<-- "batch.html"

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Sheets** | Generic | tree | From a [Sheets](sheets.md) component. Batches: see [Batches](sheets_and_clearance.md#batches). |
| **Geometry** | Generic | tree | From a [Geometry](geometry.md) component. |
| **Options** | Text | list | Optional: from [NestOptions](nest_options.md). Wins over the same option on the component. |
| **Iterations** | Integer | item | Generations. 10 to 40 is usual; more is tighter and slower. _Default: 10._ |
| **Run** | Boolean | item | True nests, and again when an input changes. False clears the result. ESC stops and keeps the best layout. _Default: false._ |

## Outputs

With **Batch** on and several geometry branches, the first index of every path is the batch.

| Parameter | Type | Description |
| --- | --- | --- |
| **Sheets** | Curve | Outlines of the sheets. |
| **Borders** | Curve | Outlines of the placed parts. |
| **All Geo** (All Geometry) | Geometry | All placed geometry. |
| **Transforms** | Transform | Moves and turns each part to its place. |
| **Sheet Id** | Integer | Sheet of each part, `-1` if it did not fit; the part then stays where you drew it. |
| **Sheet Txt** | Curve | Sheet numbers as curves. |
| **Attributes** | Geometry | Attributes, moved with their parts. |

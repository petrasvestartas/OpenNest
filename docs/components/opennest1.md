# OpenNest1

The short way: curves or surfaces go straight into the solver, without the Sheets and Geometry components. Inside it works like
[OpenNest2](opennest2.md).

| Good at | Weak at |
| --- | --- |
| Quick tests: outlines, one sheet, a **Run** toggle | No attributes, no copies per part, no rotation limit per part, no batches |
| The gap is one number, **Spacing** | Packs a little looser than OpenNest2, see [below](#how-it-works) |
| Copies the sheet as often as needed | |

## Example

<!-- player:opennest1 -->

**Files to download:**

- [⬇ opennest1.ghx](files/opennest1/opennest1.ghx) (Grasshopper 1)
- [⬇ order_of_parts.ghx](files/opennest2/order_of_parts.ghx) (Grasshopper 1), explained in [Keep Order and Input Order](sheets_and_clearance.md#keep-order-and-input-order)
- [⬇ opennest1.ghz](files/examples_gh2/opennest1/opennest1.ghz) (Grasshopper 2)

<figure class="shot" markdown>
[![Rhino with three nested sheets on the left and the OpenNest1 definition in Grasshopper 1 on the right](img/opennest1/workspace.webp)](img/opennest1/workspace.webp){ target=_blank }
<figcaption markdown>The whole workspace: the nested sheets in Rhino, the definition in Grasshopper. Click a picture to see it in full size.</figcaption>
</figure>

=== "Grasshopper 1"

    <figure class="shot" markdown>
    [![Grasshopper 1 definition with OpenNest1](img/opennest1/opennest1_canvas.webp)](img/opennest1/opennest1_canvas.webp){ target=_blank }
    <figcaption markdown>Project to Plane and Pack Objects lay the 3D panels flat. Their curves go into **Geo**, one rectangle goes into **Sheets**, and **Run** is true.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![Parts nested on three sheets](img/opennest1/opennest1_rhino.webp)](img/opennest1/opennest1_rhino.webp){ target=_blank }
    <figcaption markdown>The first three of six sheets. The gap between the parts is **Spacing**, here the default of 1. One sheet is enough as input: OpenNest1 copies it as often as needed.</figcaption>
    </figure>

=== "Grasshopper 2"

    <figure class="shot" markdown>
    [![Grasshopper 2 definition with OpenNest1](img/opennest1/gh2_opennest1_canvas.webp)](img/opennest1/gh2_opennest1_canvas.webp){ target=_blank }
    <figcaption markdown>The same definition in Grasshopper 2. **Run** is true by default, so no toggle is needed.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![Parts nested on three sheets](img/opennest1/gh2_opennest1_rhino.webp)](img/opennest1/gh2_opennest1_rhino.webp){ target=_blank }
    <figcaption markdown>The first three of six sheets.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![Rhino with three nested sheets on the left and the OpenNest1 definition in Grasshopper 2 on the right](img/opennest1/gh2_workspace.webp)](img/opennest1/gh2_workspace.webp){ target=_blank }
    <figcaption markdown>The whole workspace with Grasshopper 2.</figcaption>
    </figure>

!!! tip "A part longer than the sheet"
    OpenNest1 looks for the angle at which it fits: see [Parts longer than the sheet](long_parts.md).

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Sheets** | Geometry | tree | Sheets — closed planar surfaces (outer + holes) or closed curves. A single sheet is auto-copied so parts can overflow onto more. |
| **Geo** | Geometry | tree | Parts to nest — closed curves or planar surfaces. All data-tree branches are combined into one nest; for one nest per branch use [OpenNest2](opennest2.md) with **Batch**. |
| **Spacing** | Number | item | Gap to keep between placed parts **and from the sheet edge** (model units; 0 = OFF). See [How Spacing works](#how-spacing-works). _Default: 1._ |
| **Placement** | Integer | item | How parts are pulled together: 0 Box, 1 Gravity, 2 Squeeze, 3 Bottom Left. _Default: 1._ |
| **Tolerance** | Number | item | 0 = outlines as drawn. Above 0, vertices that lie almost on a straight line are dropped (within 1 % of this value, in model units) for speed; notches and corners stay. _Default: 0.1._ |
| **Rotations** | Integer | item | Even steps of 360°/n that a part may turn. _Default: 4._ |
| **Iterations** | Integer | item | Number of generations: how often all layouts are improved. More is tighter and slower. _Default: 6._ |
| **Seed** | Integer | item | Start number of the random choices. The same number gives the same layout. _Default: 1._ |
| **Reset** | Boolean | item | Set TRUE (wire a Button) to clear the whole component instantly and drop any running solve. _Default: false._ |
| **Run** | Boolean | item | TRUE = start the nesting solve (and re-solve on input change, live preview). FALSE = output nothing and clear the previous result (blank outputs + cleared preview). _Default: false._ |
| **Input Order** | Boolean | item | **True**: parts are placed one after another in the order you supply them; only rotation and position are optimised. Usually packs less tightly. **False**: the solver chooses the order. See [Fixed order](fixed_order.md). _Default: false._ |

**Placement** in detail: *Box* aims for the smallest bounding rectangle, *Gravity* pulls the parts towards one side of the
sheet, *Squeeze* aims for the smallest convex hull around all parts. *Bottom Left* puts every part
as far left as possible, then as low as possible.

**Rotations** is not a limit: the solver also tries angles that line up a part's longest edge. To keep parts as drawn, use
[OpenNest2](opennest2.md) with a [rotation limit per part](geometry_srf.md#rotation-limits-per-group).

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Sheets** | Curve | The sheets that got used, **as supplied** — Spacing insets the nesting container internally but never the reported outline. |
| **Geo** | Geometry | The **ORIGINAL** part outlines moved onto the sheets — same curves in, same curves out; only the position changes. Spacing is applied to a separate nesting outline, so it shows up as the gap *between* parts and never as a fatter curve. (Surface input comes back as its boundary curves; use **Transform** to move the surfaces themselves.) |
| **ID** | Integer | Polygon id number |
| **Transform** | Transform | Placement transform per part — apply it to your own input geometry and you get exactly the layout shown in the preview, Spacing included. |
| **IDS** | Integer | Sheet id number, `-1` if the part did not fit. Such a part stays where you drew it. |

## How it works

The solver places the parts one after another, tries many orders and keeps the best layout. The page of OpenNest2 shows this step
by step: [where a part can go](opennest2.md#where-can-a-part-go), [which place it takes](opennest2.md#which-place-is-taken) and
[how the order gets better](opennest2.md#which-order-is-best).

Three things are different here:

- **The first angle that fits is taken.** OpenNest2 compares up to 12 angles for every part. OpenNest1 takes the angle from the
  current order and only turns the part if it does not fit. Good angles are found by trying more orders, so more **Iterations**
  matter more here.
- **Sheets are made as needed.** One sheet is enough as input.
- **Spacing is made here** and not in the Geometry and Sheets components.

--8<-- "solver_live_opennest1.html"

Run it with **Rotations** 4 and then 16, and compare the same parts on the page of [OpenNest2](opennest2.md#try-it).

## How Spacing works

--8<-- "solver_spacing.html"

OpenNest1 takes **raw** curves and surfaces, so it has no upstream [Geometry](geometry.md) or
[Sheets](sheets.md) component to offset for it. It is therefore the **one** component that does its own
offsetting, and `Spacing` is that offset:

- every part's **nesting outline** grows by `Spacing / 2` (outers out, holes in);
- every sheet's **nesting boundary** insets by `Spacing / 2` (outer in, holes out).

Two grown outlines touching means the real parts are `Spacing / 2 + Spacing / 2 = Spacing` apart, and a grown
part touching the inset sheet boundary means the real part is `Spacing` in from the real sheet edge. The
native solver's own spacing is forced to `0`, so the gap is applied exactly once.

Crucially, only the **nesting** outline is offset. `Geo`, `Transform` and the viewport preview all carry your
ORIGINAL geometry, so the gap you see in the preview is the gap you get when you apply `Transform` yourself.

!!! tip "Equivalent in the OpenNest2 pipeline"
    `OpenNest1 Spacing = S` is the same as **Geometry → Offset = `S / 2`** plus **Sheets → Offset = `S / 2`**
    feeding [OpenNest2](opennest2.md). Those two ports are radial offsets, not gaps, which is why each is half
    of `S`.

!!! warning "When a gap goes missing"
    If a part or sheet outline cannot be offset (a degenerate ring, or an inset that consumes it) the ring
    keeps its original size and those parts get **no** gap. Because the offset is now the only source of
    spacing, the component raises a **warning** naming how many rings failed instead of silently shipping a
    zero gap. Curved boundaries are nested through a polygon that circumscribes them, so the real gap there is
    `Spacing` or a little more — never less.

# OpenNest1

The short way: curves or surfaces go straight in, no [Sheets](sheets.md) or [Geometry](geometry.md) component needed.

## How it works

Like [OpenNest2](opennest2.md#how-it-works), but every part takes the first angle that fits.

--8<-- "solver_live_opennest1.html"

## How Spacing works

--8<-- "solver_spacing.html"

**Good for**

- quick tests
- one number for the gap
- one sheet as input, copied as needed

**Less good for**

- attributes, copies, batches: use [OpenNest2](opennest2.md)
- parts with a grain: no rotation limit per part
- tight layouts: OpenNest2 compares more angles

??? note "Details"
    - Only the outline used for nesting grows. **Geo** and **Transform** carry your own curves.
    - `Spacing = S` equals **Offset** `S / 2` on both [Geometry](geometry.md) and [Sheets](sheets.md) in front of OpenNest2.
    - If an outline cannot be offset, those parts get **no** gap and the component shows a warning.
    - Curves are nested through a polygon around them, so the real gap is `S` or a little more.

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Sheets** | Geometry | tree | Closed curves or planar surfaces, with holes. One sheet is enough: it is copied as needed. |
| **Geo** | Geometry | tree | Closed curves or planar surfaces. All branches are nested together; for batches use [OpenNest2](opennest2.md). |
| **Spacing** | Number | item | Gap between parts **and to the sheet edge**. 0 = none. _Default: 1._ |
| **Placement** | Integer | item | 0 Box, 1 Gravity, 2 Squeeze, 3 Bottom Left, as **Packing** of [OpenNest2](opennest2.md#options). _Default: 1._ |
| **Tolerance** | Number | item | Drops points that lie almost on a line, within 1 % of this value. 0 = as drawn. Notches stay. _Default: 0.1._ |
| **Rotations** | Integer | item | Even steps of 360°/n. Not a limit: the solver also lines up edges. To keep parts as drawn use [OpenNest2](opennest2.md) with a [rotation limit](geometry_srf.md#rotation-limits-per-group). _Default: 4._ |
| **Iterations** | Integer | item | Generations. More is tighter and slower. _Default: 6._ |
| **Seed** | Integer | item | Same number, same layout. _Default: 1._ |
| **Reset** | Boolean | item | True stops the solver and clears the result. _Default: false._ |
| **Run** | Boolean | item | True nests, and again when an input changes. False clears the result. _Default: false._ |
| **Input Order** | Boolean | item | True: places the parts in the order you supply them; later ones may still fill gaps on earlier sheets. Usually looser. See [Fixed order](fixed_order.md). _Default: false._ |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Sheets** | Curve | The sheets that were used, as drawn. |
| **Geo** | Geometry | The original outlines at their place. Surfaces come back as curves: move them with **Transform**. |
| **ID** | Integer | Polygon id number |
| **Transform** | Transform | Moves and turns each part to its place. |
| **IDS** | Integer | Sheet id number, `-1` if the part did not fit. Such a part stays where you drew it. |

## Example

--8<-- "player_opennest1.html"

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
    <figcaption markdown>The curves go into **Geo**, one rectangle into **Sheets**.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![Parts nested on three sheets](img/opennest1/opennest1_rhino.webp)](img/opennest1/opennest1_rhino.webp){ target=_blank }
    <figcaption markdown>The first three of six sheets, **Spacing** 1.</figcaption>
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

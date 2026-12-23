# Geometry

Prepares curves as parts: outlines, holes and what is drawn on them.

--8<-- "player_geometry.html"

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Outlines** | Geometry | tree | Closed curves or planar surfaces. One branch per part: its outline and its holes.<br>In a flat list a curve inside another one is its hole, and the parts are sorted by size unless **Keep Order** is on. Invalid items are left out with a warning. |
| **Simplify** | Number | item | Curves become polygons for nesting, with pieces of about this length (model units).<br>0 = keep every vertex, slow. Above 0 = faster; keep it small compared with notches. Below 0 = only straight runs are merged, the number itself has no effect.<br>You get your original curves back. [More](outline_detail.md). _Default: -100._ |
| **Hull** | Boolean | item | True = nest the convex hull. Faster, but closes [all notches](outline_detail.md#hull). _Default: false._ |
| **Copies** | Integer | list | One value for all parts, or one per part. A shorter list repeats. Empty = 1. See [One value per part](#one-value-per-part). |
| **Offset** | Number | item | Each part grows by this value (model units), so the gap between two parts is **twice** this value. 0 = parts may touch. See [Clearance](sheets_and_clearance.md#clearance). _Default: 0._ |
| **Rotations** | Integer | list | [Rotation limit](geometry_srf.md#rotation-limits-per-group): one value, or one per part. Empty or 0 = no limit, 1 = as drawn, 2 = half turns, 4 = quarter turns, N = steps of 360/N degrees. A part [longer than the sheet](long_parts.md) needs no limit. |
| **Keep Order** | Boolean | item | For flat lists. True = the parts come out in your order, False = largest first. A tree always keeps its order. For the order of **placing** see [Input order](sheets_and_clearance.md#input-order). _Default: false._ |
| **Attributes** | Geometry | tree | Drawings, points or text that move with a part: branch i belongs to part i. With a flat list of outlines every attribute goes to every part. |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Geometry** | Generic | Parts for a solver |
| **Borders** | Curve | Outlines of each part |

## Example file

- [⬇ small_geometry.ghx](files/geometry/small_geometry.ghx) (Grasshopper 1), the example above
- [⬇ small_geometry.ghz](files/examples_gh2/geometry/small_geometry.ghz) (Grasshopper 2), the example above
- [⬇ geometry.ghx](files/geometry/geometry.ghx) (Grasshopper 1), the whole example
- [⬇ order_of_parts.ghx](files/opennest2/order_of_parts.ghx) (Grasshopper 1)

??? note "Pictures from Rhino"

    <figure class="shot" markdown>
    [![Grasshopper 1 definition with Sheets, Geometry and OpenNest2](img/geometry/geometry_canvas.webp)](img/geometry/geometry_canvas.webp){ target=_blank }
    <figcaption markdown>The outlines go into **Outlines**, the number of each part into **Copies**.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![18 nested parts, small ones lie in the holes of the frames](img/geometry/geometry_rhino.webp)](img/geometry/geometry_rhino.webp){ target=_blank }
    <figcaption markdown>Three outlines, six copies of each. The frames keep their holes, and small parts go in.</figcaption>
    </figure>

### One value per part

In a flat list, **Copies** and **Rotations** follow the order of your outlines, and holes are not counted: for a plate, its hole and a disc, `4, 1` means 4 plates and 1 disc.

??? note "Details"

    - All branches make **one** Geometry object. For [batches](sheets_and_clearance.md#batches) use one Geometry per batch.
    - A list with one value for every curve, holes included, is read as in release 2.99 and older. The component then shows a remark.
    - Files saved before **Keep Order** existed do not show it: place a new component.
    - Curved edges may deviate by 3.5e-6 of the diagonal of the largest part, 0.02 mm for a plate of 5.7 m, never less than the model tolerance.
    - **Offset** is round. The gap is never smaller than asked for, and at most 2 % larger.

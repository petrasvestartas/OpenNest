# Geometry

Prepares parts for nesting: separates outlines (with holes) from attached attributes; optional simplify, convex hull and copies.

## Example

**Files to download:**

- [⬇ geometry.ghx](files/geometry/geometry.ghx) (Grasshopper 1)
- [⬇ order_of_parts.ghx](files/opennest2/order_of_parts.ghx) (Grasshopper 1), explained in [Keep Order and Input Order](sheets_and_clearance.md#keep-order-and-input-order)

<figure class="shot" markdown>
[![Rhino with three nested parts on the left and the Geometry definition in Grasshopper 1 on the right](img/geometry/workspace.webp)](img/geometry/workspace.webp){ target=_blank }
<figcaption markdown>The whole workspace: the nested parts in Rhino, the definition in Grasshopper. Click a picture to see it in full size.</figcaption>
</figure>

<figure class="shot" markdown>
[![Grasshopper 1 definition with Geometry, its outlines and its attributes](img/geometry/geometry_canvas.webp)](img/geometry/geometry_canvas.webp){ target=_blank }
<figcaption markdown>The outlines go into **Outlines** and the engraving into **Attributes**, both as data trees: branch i of one belongs to branch i of the other.</figcaption>
</figure>

<figure class="shot" markdown>
[![Three nested parts with holes, engraving lines and points](img/geometry/geometry_rhino.webp)](img/geometry/geometry_rhino.webp){ target=_blank }
<figcaption markdown>The nested parts keep their hole, their engraving lines and their points. The sheet goes on to the right.</figcaption>
</figure>

!!! tip "A part longer than the sheet"
    Leave **Rotations** empty (Grasshopper 1) or 0 (Grasshopper 2). A number is a limit: see [Parts longer than the sheet](long_parts.md).

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Outlines** | Geometry | tree | Closed curves OR planar surfaces (cast per type internally).<br>For parts with holes, put each part (outline and its holes) in its own data-tree branch; the largest curve is the outline.<br>With a flat list, a curve inside another curve is taken as its hole, and the parts come out in **another order**. To keep your order, set **Keep Order** to True or graft the list.<br>Empty and invalid items are left out with a warning. |
| **Simplify** | Number | item | How curves become polygons for nesting; your original curves are returned.<br>0 = keep every vertex, curves are sampled finely.<br>Above 0 = simplify: curves are divided into pieces of about this length. Faster; keep it small compared with the notches other parts must fit into.<br>Below 0 = automatic: curves are sampled finely, straight runs are merged. The size of the number has no effect.<br>See [Speed and outline detail](outline_detail.md). _Default: -100._ |
| **Hull** | Boolean | item | Replace each outline with its convex hull for nesting. Faster, but it closes all notches: see [Speed and outline detail](outline_detail.md#hull). _Default: false._ |
| **Copies** | Integer | list | Copies per part: one value for all parts, or one per part. A shorter list repeats (2, 3 = 2, 3, 2, 3, …); empty = 1.<br>With a flat list, see [One value per part](#one-value-per-part). |
| **Offset** | Number | item | Clearance offset for NESTING only (model units; 0 = OFF, fast).<br>Each part outline grows by this value and its holes shrink by it. The gap between two parts is **twice** this value, because both grow. See [Clearance](sheets_and_clearance.md#clearance).<br>The original curves are what you get back. _Default: 0._ |
| **Rotations** | Integer | list | OPTIONAL per-part rotation limit: one value for all parts, or one per part (a shorter list repeats).<br>Empty / 0 = part inherits the solver's global Rotations setting (default).<br>N > 0 = THIS part may only use N orientations (360/N degree steps).<br>1 = fixed, no rotation (e.g. grain direction).<br>Lets rectangular parts stay at 4 orientations while freeform parts rotate freely in ONE nest.<br>Works with OpenNest2, OpenNestCollision and OpenNestConstructive.<br>With a flat list, see [One value per part](#one-value-per-part).<br>See [Rotation limits per group](geometry_srf.md#rotation-limits-per-group). |
| **Keep Order** | Boolean | item | Order of the parts in the output when the outlines come as a flat list.<br>True = the order you supply them in. False = largest part first. A data tree always keeps your order.<br>The solver still chooses the order of placing; for that, see [Input order](sheets_and_clearance.md#input-order).<br>Components saved before this input existed do not show it; place a new Geometry component to get it. _Default: false._ |
| **Attributes** | Geometry | tree | Extra geometry that moves with each part: points, lines, surfaces, meshes.<br>Data tree: branch i belongs to part i.<br>With a flat list of outlines, every attribute goes to every part, so use a data tree when you have attributes. |

All branches together make **one** Geometry object. For one nest per branch ([Batch](sheets_and_clearance.md#batches)) you need several, for example one Geometry (Surfaces) branch per batch.

### One value per part

In a data tree the first value of **Copies** and **Rotations** belongs to the first branch, and so on. In a flat list the
values follow the order of your outlines, and holes are left out of the count: for a plate, its hole and a disc, `4, 1` gives the
plate 4 and the disc 1. Keep Order makes no difference here.

A list with one value for every outline, holes included, is read as in release 2.99 and older: one
value per outline. The component then shows a remark.

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Geometry** | Generic | Prepared parts ready for nesting |
| **Borders** | Curve | Outline border curves per part |

## Curve sampling

For most work you do not need this section. [Speed and outline detail](outline_detail.md) explains the settings in short.

Curved edges are sampled with chords that stay on the true curve, and the largest allowed chord deviation is capped at 3.5e-6 of the largest outline bounding-box diagonal in the input (e.g. 0.02 mm when the biggest part is a 5.7 m plate, never below the model tolerance), so long shallow arcs no longer force a millimetre-scale outward allowance around the whole part; with Simplify < 0, straight runs are then simplified by Ramer-Douglas-Peucker at that same deviation (curve samples are kept).

The clearance **Offset** is applied as a round (exact) offset: outers grow and holes shrink by the Minkowski sum with a disk of that radius (fillet chords within clamp(0.4% of the offset, 0.01 mm, 0.05 mm) of the true arc), so convex corners get exactly the requested gap instead of the larger mitre tip; sheet margins keep sharp corners.

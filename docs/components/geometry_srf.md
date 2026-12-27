# Geometry (Surfaces)

Prepares planar surfaces as parts. Holes come from the surface.

--8<-- "player_geometry_surface.html"

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Surfaces** | Brep | list | Planar surfaces, one per part. Each branch is a [batch](sheets_and_clearance.md#batches) of its own. |
| **Simplify** | Number | item | Curves become polygons for nesting, with pieces of about this length (model units).<br>0 = keep every vertex, slow. Above 0 = faster; keep it small compared with notches. Below 0 = only straight runs are merged, the number itself has no effect.<br>You get your original curves back. [More](outline_detail.md). _Default: -100._ |
| **Hull** | Boolean | item | True = nest the convex hull. Faster, but closes [all notches](outline_detail.md#hull). _Default: false._ |
| **Copies** | Integer | list | One value for all parts, or one per part. A shorter list repeats. Empty = 1. |
| **Offset** | Number | item | Each part grows by this value (model units), so the gap between two parts is **twice** this value. 0 = parts may touch. See [Clearance](sheets_and_clearance.md#clearance). _Default: 0._ |
| **Rotations** | Integer | list | [Rotation limit](#rotation-limits-per-group): one value, or one per part. Empty or 0 = no limit, 1 = as drawn, 2 = half turns, 4 = quarter turns, N = steps of 360/N degrees. |
| **Attributes** | Geometry | tree | Drawings, points or text that move with a part: branch i belongs to surface i. Use + for more inputs. |
| **Grain** | Number | list | Direction of the [grain](sheets_and_clearance.md#grain) in the drawing, in degrees from X, counter-clockwise: one value, or one per part. Empty = no grain, the part turns as **Rotations** allows. |
| **Not Opposite** | Boolean | item | True = the grain points the same way on every part, for patterns with a top and a bottom. False = half turns are allowed. _Default: false._ |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Geometry** | Generic | Parts for a solver |
| **Borders** | Curve | Outlines of each part |

## Rotation limits per group

One component per group, each with its own **Rotations**, joined by [Merge](merge.md). A limit wins over the **Rotations** option of the solver. A part that fits at none of the given steps is left out.

--8<-- "player_rotation_per_part.html"

- [OpenNestCollision](opennest_collision.md) turns a part without a limit freely.
- Release 2.96 and older ignore a single value for several parts: give one value per part.

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/geometry_srf/small_geometry_surface.ghx){ title="small_geometry_surface.ghx" } [Grasshopper 2](files/examples_gh2/geometry_srf/small_geometry_surface.ghz){ title="small_geometry_surface.ghz" }

<b>Larger example</b> [Grasshopper 1](files/geometry_srf/geometry_surface.ghx){ title="geometry_surface.ghx" }

<b>Rotation limits</b> [Grasshopper 1](files/geometry_srf/small_rotation_per_part.ghx){ title="small_rotation_per_part.ghx" } [Grasshopper 2](files/examples_gh2/geometry_srf/small_rotation_per_part.ghz){ title="small_rotation_per_part.ghz" } [Larger, Grasshopper 1](files/geometry_srf/rotation_per_part.ghx){ title="rotation_per_part.ghx" }

</div>

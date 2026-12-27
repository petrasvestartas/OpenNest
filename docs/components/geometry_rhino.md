# Geometry (Rhino)

Makes parts from Rhino objects. One layer holds the outlines, everything else moves along.

--8<-- "player_geometry_rhino.html"

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Layer** | Text | item | Layer of the part outlines, which must be curves. Objects on other layers become attributes. |
| **Copies** | Integer | list | One value for all parts, or one per part. A shorter list repeats. Empty = 1. |
| **Simplify** | Number | list | First value: as in [Geometry](geometry.md). Second value: 1 = convex hull, 0 = off. _Default: 0, 0._ |
| **Sort** | Number | item | Order inside a part: 0 = as supplied, 1 = by containment, open and closed curves apart, other = by containment. _Default: 1._ |
| **Offset** | Number | item | Each part grows by this value (model units), so the gap between two parts is **twice** this value. 0 = parts may touch. See [Clearance](sheets_and_clearance.md#clearance). _Default: 0._ |
| **Rotations** | Integer | list | [Rotation limit](geometry_srf.md#rotation-limits-per-group): one value, or one per part. Empty or 0 = no limit, 1 = as drawn, 2 = half turns, 4 = quarter turns, N = steps of 360/N degrees. |
| **Guid** | Generic | tree | The Rhino objects, one branch per part. |
| **Grain** | Number | list | Direction of the [grain](sheets_and_clearance.md#grain) in the drawing, in degrees from X, counter-clockwise: one value, or one per part. Empty = no grain, the part turns as **Rotations** allows. |
| **Not Opposite** | Boolean | item | True = the grain points the same way on every part, for patterns with a top and a bottom. False = half turns are allowed. _Default: false._ |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Geometry** | Generic | Parts for a solver |
| **Borders** | Curve | Outlines of each part |
| **BC** | Curve | Original outlines of each part |
| **Groups** | Integer | Rhino groups of each part |
| **All** | Geometry | All objects of each part |

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/geometry_rhino/small_geometry_rhino.ghx){ title="small_geometry_rhino.ghx" } [Grasshopper 2](files/examples_gh2/geometry_rhino/small_geometry_rhino.ghz){ title="small_geometry_rhino.ghz" } [Rhino model](files/geometry_rhino/rhino_objects.3dm){ title="rhino_objects.3dm" }

<b>Larger example</b> [Grasshopper 1](files/geometry_rhino/rhino_objects.ghx){ title="rhino_objects.ghx" }

</div>

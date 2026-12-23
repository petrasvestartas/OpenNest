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

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Geometry** | Generic | Parts for a solver |
| **Borders** | Curve | Outlines of each part |
| **BC** | Curve | Original outlines of each part |
| **Groups** | Integer | Rhino groups of each part |
| **All** | Geometry | All objects of each part |

## Example file

- [⬇ rhino_objects.3dm](files/geometry_rhino/rhino_objects.3dm) (Rhino model)
- [⬇ rhino_objects.ghx](files/geometry_rhino/rhino_objects.ghx) (Grasshopper 1)

??? note "Pictures from Rhino"

    <figure class="shot" markdown>
    [![Grasshopper 1 definition with Geometry (Rhino)](img/geometry_rhino/rhino_objects_canvas.webp)](img/geometry_rhino/rhino_objects_canvas.webp){ target=_blank }
    <figcaption markdown>Open the Rhino model first. **Layer** names the layer of the outlines, **Guid** holds the referenced objects.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![One closed outline from the Rhino model](img/geometry_rhino/rhino_objects_rhino.webp)](img/geometry_rhino/rhino_objects_rhino.webp){ target=_blank }
    <figcaption markdown>The outline that the component found on the layer, ready for a solver. [Merge](merge.md) shows two of these components in a complete nest.</figcaption>
    </figure>

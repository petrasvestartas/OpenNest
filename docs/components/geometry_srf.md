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

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Geometry** | Generic | Parts for a solver |
| **Borders** | Curve | Outlines of each part |

## Rotation limits per group

One component per group, each with its own **Rotations**, joined by [Merge](merge.md). A limit wins over the **Rotations** option of the solver.

### Example: three groups

--8<-- "player_rotation_per_part.html"

??? note "Details"

    - [OpenNestCollision](opennest_collision.md) turns a part without a limit freely. Its **Rotations** option only sets the number of start angles; 1 = parts are not turned.
    - Release 2.96 and older ignore a single value for several parts: give one value per part.

## Example file

- [⬇ geometry_surface.ghx](files/geometry_srf/geometry_surface.ghx) (Grasshopper 1)
- [⬇ rotation_per_part.ghx](files/geometry_srf/rotation_per_part.ghx) (Grasshopper 1)

??? note "Pictures from Rhino"

    <figure class="shot" markdown>
    [![Grasshopper 1 definition with Geometry (Surfaces) and OpenNestCollision](img/geometry_srf/geometry_surface_canvas.webp)](img/geometry_srf/geometry_surface_canvas.webp){ target=_blank }
    <figcaption markdown>Planar surfaces go straight into Geometry (Surfaces). The options of the solver are open.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![Ring segments nested on four sheets](img/geometry_srf/geometry_surface_rhino.webp)](img/geometry_srf/geometry_surface_rhino.webp){ target=_blank }
    <figcaption markdown>The result in Rhino: ring segments lie inside each other. No **Offset** is set, so the parts nearly touch.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![Rhino with 37 nested parts and the definition in Grasshopper 1](img/geometry_srf/rotation_workspace.webp)](img/geometry_srf/rotation_workspace.webp){ target=_blank }
    <figcaption markdown>The whole workspace: the nested sheet in Rhino, the definition in Grasshopper.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![Grasshopper 1 definition with three Geometry (Surfaces) components, Merge and OpenNest2](img/geometry_srf/rotation_per_part_canvas.webp)](img/geometry_srf/rotation_per_part_canvas.webp){ target=_blank }
    <figcaption markdown>Every group has its own Geometry (Surfaces) component with its own **Rotations**. [Merge](merge.md) joins them for one solver.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![Plates in one direction, corner pieces at right angles, curved strips at any angle](img/geometry_srf/rotation_per_part_rhino.webp)](img/geometry_srf/rotation_per_part_rhino.webp){ target=_blank }
    <figcaption markdown>The result in Rhino: the fixed plates all lie as drawn, the corner pieces turn by right angles, and the curved strips take any angle.</figcaption>
    </figure>

# Geometry (Surfaces)

Builds nesting parts from planar surfaces instead of curves; holes are read from the surface boundaries.

## Example

**Files to download:**

- [⬇ geometry_surface.ghx](files/geometry_srf/geometry_surface.ghx) (Grasshopper 1)
- [⬇ rotation_per_part.ghx](files/geometry_srf/rotation_per_part.ghx) (Grasshopper 1), explained in [Example: three groups](#example-three-groups)

<figure class="shot" markdown>
[![Grasshopper 1 definition with Geometry (Surfaces) and OpenNestCollision](img/geometry_srf/geometry_surface_canvas.webp)](img/geometry_srf/geometry_surface_canvas.webp){ target=_blank }
<figcaption markdown>Planar surfaces go straight into Geometry (Surfaces). The options of the solver are open. Click a picture to see it in full size.</figcaption>
</figure>

<figure class="shot" markdown>
[![Ring segments nested on four sheets](img/geometry_srf/geometry_surface_rhino.webp)](img/geometry_srf/geometry_surface_rhino.webp){ target=_blank }
<figcaption markdown>The result in Rhino: ring segments lie inside each other. No **Offset** is set, so the parts nearly touch.</figcaption>
</figure>

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Surfaces** | Brep | list | Planar surfaces, one part each. Each data-tree branch gives its own Geometry object, which the solvers nest as a separate [batch](sheets_and_clearance.md#batches). |
| **Simplify** | Number | item | How curves become polygons for nesting; your original curves are returned.<br>0 = keep every vertex, curves are sampled finely.<br>Above 0 = simplify: curves are divided into pieces of about this length. Faster; keep it small compared with the notches other parts must fit into.<br>Below 0 = automatic: curves are sampled finely, straight runs are merged. The size of the number has no effect.<br>See [Speed and outline detail](outline_detail.md). _Default: -100._ |
| **Hull** | Boolean | item | Replace each outline with its convex hull for nesting. Faster, but it closes all notches: see [Speed and outline detail](outline_detail.md#hull). _Default: false._ |
| **Copies** | Integer | list | Copies per part: one value for all parts, or one per part. A shorter list repeats (2, 3 = 2, 3, 2, 3, …); empty = 1. |
| **Offset** | Number | item | Clearance offset for NESTING only (model units; 0 = OFF, fast).<br>Each part outline grows by this value and its holes shrink by it. The gap between two parts is **twice** this value, because both grow. See [Clearance](sheets_and_clearance.md#clearance).<br>The original curves are what you get back. _Default: 0._ |
| **Rotations** | Integer | list | OPTIONAL per-part rotation limit: one value for all parts, or one per part (a shorter list repeats).<br>Empty / 0 = part inherits the solver's global Rotations setting (default).<br>N > 0 = THIS part may only use N orientations (360/N degree steps).<br>1 = fixed, no rotation (e.g. grain direction).<br>Lets rectangular parts stay at 4 orientations while freeform parts rotate freely in ONE nest.<br>See [Rotation limits per group](#rotation-limits-per-group). |
| **Attributes** | Geometry | tree | Extra geometry that moves with each part: points, lines, surfaces, meshes.<br>Data tree: branch i belongs to surface i. Use + on the component to add more Attributes inputs. |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Geometry** | Generic | Nesting parts ready for the solver. |
| **Borders** | Curve | Outline curves of each part. |

## Rotation limits per group

Give groups of parts different rotation limits in one nest: use one Geometry (Surfaces) component per group, set
**Rotations** on each, and join them with [Merge](merge.md). This works the same way with [Geometry](geometry.md) and
[Geometry (Rhino)](geometry_rhino.md).

| Rotations | The part may turn |
| --- | --- |
| empty or `0` | freely, using the solver's own **Rotations** option |
| `1` | never; it stays as drawn (grain direction) |
| `2` | by half turns only: 0 and 180 degrees |
| `4` | by quarter turns: 0, 90, 180 and 270 degrees |
| `N` | in steps of 360/N degrees |

- **One value** applies to all parts of that component.
- **A list** gives one value per part. A shorter list repeats: `4, 1` becomes `4, 1, 4, 1, ...`
- The value of a part wins over the solver's **Rotations** option.
- In [OpenNestCollision](opennest_collision.md), a part with an empty or `0` value turns freely: the solver's
  **Rotations** option only sets how many start angles it tries, and the part can end at any angle in between.

!!! note "Release 2.96 and older: one value per part"
    There this component ignores a single value when it has more than one part. Give it one
    value per part: connect the value to **Repeat Data** and set its Length to the number of parts. After changing only
    Rotations, switch **Run** off and on again.

### Example: three groups

- [⬇ rotation_per_part.ghx](files/geometry_srf/rotation_per_part.ghx) (Grasshopper 1)

37 parts for one sheet of 2500 x 1250 mm, in three groups:

| Group | Parts | Rotations | Result |
| --- | --- | --- | --- |
| Fixed | 8 plates | `1` | all stay as drawn |
| Limited | 17 corner pieces | `4` | only 0, 90, 180 and 270 degrees |
| Free | 12 curved strips | nothing connected | any angle that fits |

The **Rotations** option of OpenNest2 is 12. It counts for the free group only, because the other two have their own
limit. A free part also tries the directions of its own edges, so its angle need not be a multiple of 30 degrees.

--8<-- "rotation_per_part.html"

To try it: set **Run** to true, then change the **Rotations** slider of the fixed group from 1 to 2 and run again.

<figure class="shot" markdown>
[![Rhino with 37 nested parts in three colours and the definition in Grasshopper 1](img/geometry_srf/rotation_workspace.webp)](img/geometry_srf/rotation_workspace.webp){ target=_blank }
<figcaption markdown>The whole workspace: the nested sheet in Rhino, the definition in Grasshopper. Click a picture to see it in full size.</figcaption>
</figure>

<figure class="shot" markdown>
[![Grasshopper 1 definition with three Geometry (Surfaces) components, Merge and OpenNest2](img/geometry_srf/rotation_per_part_canvas.webp)](img/geometry_srf/rotation_per_part_canvas.webp){ target=_blank }
<figcaption markdown>Every group has its own Geometry (Surfaces) component with its own **Rotations**. [Merge](merge.md) joins them for one solver.</figcaption>
</figure>

<figure class="shot" markdown>
[![Blue plates in one direction, yellow corner pieces at right angles, green strips at any angle](img/geometry_srf/rotation_per_part_rhino.webp)](img/geometry_srf/rotation_per_part_rhino.webp){ target=_blank }
<figcaption markdown>The result in Rhino: the fixed plates (blue) all lie as drawn, the corner pieces (yellow) turn by right angles, and the strips (green) take any angle.</figcaption>
</figure>

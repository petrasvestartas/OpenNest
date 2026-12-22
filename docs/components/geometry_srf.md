# Geometry (Surfaces)

Builds nesting parts from planar surfaces instead of curves; holes are read from the surface boundaries.

## Example

**Files to download:**

- [⬇ geometry_surface.ghx](files/geometry_srf/geometry_surface.ghx) (Grasshopper 1)

--8<-- "wiring_geometry_srf.html"

![geometry_srf — geometry_surface_screenshot](img/geometry_srf/geometry_surface_screenshot.png)

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Surfaces** | Brep | list | Planar surfaces, one part each. Each data-tree branch gives its own Geometry object, which the solvers nest as a separate [batch](sheets_and_clearance.md#batches). |
| **Simplify** | Number | item | How curves become polygons for nesting.<br>0 = keep all vertices.<br>Above 0 = divide by this distance.<br>Below 0 = automatic: curves are sampled, straight runs are merged. _Default: -100._ |
| **Hull** | Boolean | item | Use the convex hull of each simplified outline. _Default: false._ |
| **Copies** | Integer | list | Copies per part, one value per part. Parts without a value get the first value; empty = 1. |
| **Offset** | Number | item | Clearance offset for NESTING only (model units; 0 = OFF, fast).<br>Each part outline grows by this value and its holes shrink by it. The gap between two parts is **twice** this value, because both grow. See [Clearance](sheets_and_clearance.md#clearance).<br>The original curves are what you get back. _Default: 0._ |
| **Rotations** | Integer | list | OPTIONAL per-part rotation constraint (one value per part; parts without a value get the first one, like Copies).<br>Empty / 0 = part inherits the solver's global Rotations setting (default).<br>N > 0 = THIS part may only use N orientations (360/N degree steps).<br>1 = fixed, no rotation (e.g. grain direction).<br>Lets rectangular parts stay at 4 orientations while freeform parts rotate freely in ONE nest. |
| **Attributes** | Geometry | tree | Extra geometry that moves with each part: points, lines, surfaces, meshes.<br>Data tree: branch i belongs to surface i. Use + on the component to add more Attributes inputs. |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Geometry** | Generic | Nesting parts ready for the solver. |
| **Borders** | Curve | Outline curves of each part. |

# Project to Plane

Projects a polyline onto its best-fit plane and returns that plane.

## Example

**Files to download:**

- [⬇ project_to_plane.ghx](files/project/project_to_plane.ghx) (Grasshopper 1)
- [⬇ project_to_plane.ghz](files/examples_gh2/project/project_to_plane.ghz) (Grasshopper 2)

=== "Grasshopper 1"

    <figure class="shot" markdown>
    [![Grasshopper 1 definition with Project to Plane](img/project/project_to_plane_canvas.webp)](img/project/project_to_plane_canvas.webp){ target=_blank }
    <figcaption markdown>One polyline per branch goes in, the flat polyline and its plane come out. Click a picture to see it in full size.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![A dome of flat polygons, each with a small plane axis](img/project/project_to_plane_rhino.webp)](img/project/project_to_plane_rhino.webp){ target=_blank }
    <figcaption markdown>Every polygon of the dome is now flat. The red and green lines are the axes of its plane.</figcaption>
    </figure>

=== "Grasshopper 2"

    <figure class="shot" markdown>
    [![Grasshopper 2 definition with Project to Plane](img/project/gh2_project_to_plane_canvas.webp)](img/project/gh2_project_to_plane_canvas.webp){ target=_blank }
    <figcaption markdown>The same in Grasshopper 2.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![A dome of flat polygons](img/project/gh2_project_to_plane_rhino.webp)](img/project/gh2_project_to_plane_rhino.webp){ target=_blank }
    <figcaption markdown>The flat polygons in Rhino, every plane in the middle of its polygon.</figcaption>
    </figure>

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Polyline** (P) | Curve | item | Polyline to project |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Polyline** (P) | Curve | Projected polyline |
| **Plane** (Pl) | Plane | Best-fit plane. Its origin is the first corner in Grasshopper 1, the middle of the polygon in Grasshopper 2. |

# Project to Plane

Makes a polyline flat and gives its plane.

--8<-- "player_project_to_plane.html"

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Polyline** (P) | Curve | item | A polyline that is not quite flat |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Polyline** (P) | Curve | The flat polyline |
| **Plane** (Pl) | Plane | Its plane. Origin: first corner in Grasshopper 1, middle in Grasshopper 2. |

## Example file

- [⬇ project_to_plane.ghx](files/project/project_to_plane.ghx) (Grasshopper 1)
- [⬇ project_to_plane.ghz](files/examples_gh2/project/project_to_plane.ghz) (Grasshopper 2)

??? note "Pictures from Rhino"

    === "Grasshopper 1"

        <figure class="shot" markdown>
        [![Grasshopper 1 definition with Project to Plane](img/project/project_to_plane_canvas.webp)](img/project/project_to_plane_canvas.webp){ target=_blank }
        <figcaption markdown>One polyline per branch goes in, the flat polyline and its plane come out.</figcaption>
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

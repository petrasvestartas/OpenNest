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

## Example files

- [⬇ project_to_plane.ghx](files/project/project_to_plane.ghx) (Grasshopper 1)
- [⬇ project_to_plane.ghz](files/examples_gh2/project/project_to_plane.ghz) (Grasshopper 2)

<figure class="shot" markdown>
[![A dome of flat polygons, each with a small plane axis](img/project/project_to_plane_rhino.webp)](img/project/project_to_plane_rhino.webp){ target=_blank }
<figcaption markdown>Flat polygons with their planes in Rhino.</figcaption>
</figure>

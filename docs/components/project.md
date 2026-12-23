# Project to Plane

Makes a polyline flat and gives its plane.

--8<-- "player_project_to_plane.html"

## Inputs { .fold }

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Polyline** (P) | Curve | item | A polyline that is not quite flat |

## Outputs { .fold }

| Parameter | Type | Description |
| --- | --- | --- |
| **Polyline** (P) | Curve | The flat polyline |
| **Plane** (Pl) | Plane | Its plane. Origin: first corner in Grasshopper 1, middle in Grasshopper 2. |

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/project/project_to_plane.ghx){ title="project_to_plane.ghx" } [Grasshopper 2](files/examples_gh2/project/project_to_plane.ghz){ title="project_to_plane.ghz" }

</div>

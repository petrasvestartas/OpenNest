# Principal Component Analysis

Finds the smallest box around points. It follows the edges, also of cubes and squares.

--8<-- "player_principal_component_analysis.html"

## Inputs { .fold }

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Points** (P) | Point | list | Points in a plane or in space |

## Outputs { .fold }

| Parameter | Type | Description |
| --- | --- | --- |
| **P** (Plane) | Plane | Plane of the box |
| **B** (Box) | Box | The box |
| **Pt** (Points) | Point | Its 8 corners |

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/pca/principal_component_analysis.ghx){ title="principal_component_analysis.ghx" } [Grasshopper 2](files/examples_gh2/pca/principal_component_analysis.ghz){ title="principal_component_analysis.ghz" }

</div>

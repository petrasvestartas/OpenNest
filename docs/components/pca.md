# Principal Component Analysis

Finds the smallest box around points. It follows the edges, also of cubes and squares.

--8<-- "player_principal_component_analysis.html"

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Points** (P) | Point | list | Points in a plane or in space |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **P** (Plane) | Plane | Plane of the box |
| **B** (Box) | Box | The box |
| **Pt** (Points) | Point | Its 8 corners |

## Example files

- [⬇ principal_component_analysis.ghx](files/pca/principal_component_analysis.ghx) (Grasshopper 1)
- [⬇ principal_component_analysis.ghz](files/examples_gh2/pca/principal_component_analysis.ghz) (Grasshopper 2)

<figure class="shot" markdown>
[![A cloud of points in its smallest box](img/pca/principal_component_analysis_rhino.webp)](img/pca/principal_component_analysis_rhino.webp){ target=_blank }
<figcaption markdown>The points and their smallest box in Rhino.</figcaption>
</figure>

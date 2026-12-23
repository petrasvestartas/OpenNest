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

## Example file

- [⬇ principal_component_analysis.ghx](files/pca/principal_component_analysis.ghx) (Grasshopper 1)
- [⬇ principal_component_analysis.ghz](files/examples_gh2/pca/principal_component_analysis.ghz) (Grasshopper 2)

??? note "Pictures from Rhino"

    === "Grasshopper 1"

        <figure class="shot" markdown>
        [![Grasshopper 1 definition with Principal Component Analysis](img/pca/principal_component_analysis_canvas.webp)](img/pca/principal_component_analysis_canvas.webp){ target=_blank }
        <figcaption markdown>Points go in, the plane and the box come out.</figcaption>
        </figure>

        <figure class="shot" markdown>
        [![A cloud of points in its smallest box](img/pca/principal_component_analysis_rhino.webp)](img/pca/principal_component_analysis_rhino.webp){ target=_blank }
        <figcaption markdown>The box (red) follows the direction of the points, not the world axes.</figcaption>
        </figure>

    === "Grasshopper 2"

        <figure class="shot" markdown>
        [![Grasshopper 2 definition with Principal Component Analysis](img/pca/gh2_principal_component_analysis_canvas.webp)](img/pca/gh2_principal_component_analysis_canvas.webp){ target=_blank }
        <figcaption markdown>The same in Grasshopper 2.</figcaption>
        </figure>

        <figure class="shot" markdown>
        [![A cloud of points in its smallest box](img/pca/gh2_principal_component_analysis_rhino.webp)](img/pca/gh2_principal_component_analysis_rhino.webp){ target=_blank }
        <figcaption markdown>The same points in Rhino.</figcaption>
        </figure>

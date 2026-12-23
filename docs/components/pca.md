# Principal Component Analysis

Returns an oriented bounding box aligned to a point set's **edges** — a minimum‑area rectangle for flat (planar) inputs and a minimum‑volume box for solids — together with the aligned plane and the box's 8 corner points. Unlike a plain covariance‑PCA, the box stays edge‑aligned even for cubes, squares, and other symmetric shapes.

## Example

**Files to download:**

- [⬇ principal_component_analysis.ghx](files/pca/principal_component_analysis.ghx) (Grasshopper 1)
- [⬇ principal_component_analysis.ghz](files/examples_gh2/pca/principal_component_analysis.ghz) (Grasshopper 2)

=== "Grasshopper 1"

    <figure class="shot" markdown>
    [![Grasshopper 1 definition with Principal Component Analysis](img/pca/principal_component_analysis_canvas.webp)](img/pca/principal_component_analysis_canvas.webp){ target=_blank }
    <figcaption markdown>Points go in, the plane and the box come out. Click a picture to see it in full size.</figcaption>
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

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Points** (P) | Point | list | Point set to analyze |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **P** (Plane) | Plane | Principal-axis aligned plane |
| **B** (Box) | Box | Oriented bounding box |
| **Pt** (Points) | Point | Bounding box corner points |

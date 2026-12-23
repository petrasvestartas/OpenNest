# Merge

Joins parts with different settings for one solver. Zoom in and press + for more inputs.

--8<-- "player_merge.html"

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Geometry** (G) | Generic | list | Parts from a Geometry component. |
| **Geometry** (G) | Generic | list | More parts. |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Geometry** (G) | Generic | All parts together |

## Example file

- [⬇ merge.3dm](files/merge/merge.3dm) (Rhino model)
- [⬇ merge.ghx](files/merge/merge.ghx) (Grasshopper 1)
- [⬇ rotation_per_part.ghx](files/geometry_srf/rotation_per_part.ghx) (Grasshopper 1)

??? note "Pictures from Rhino"

    <figure class="shot" markdown>
    [![Grasshopper 1 definition with two Geometry (Rhino) components, Merge and OpenNest2](img/merge/merge_canvas.webp)](img/merge/merge_canvas.webp){ target=_blank }
    <figcaption markdown>Open the Rhino model first. Two Geometry (Rhino) components with different **Layer** and **Copies** go through Merge into one solver.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![Parts of both groups nested on one sheet](img/merge/merge_rhino.webp)](img/merge/merge_rhino.webp){ target=_blank }
    <figcaption markdown>Parts of both groups share one sheet. The sheet goes on to the right.</figcaption>
    </figure>

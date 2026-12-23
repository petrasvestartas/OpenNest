# Simplify

Removes vertices from an outline. The original always stays inside, so nested parts do not overlap.

--8<-- "player_simplify.html"

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Curves** | Curve | list | Closed curves |
| **Simplify** | Number | item | Largest distance of a removed vertex from the new line (model units). Larger = fewer vertices. 0 = only clean. _Default: 0.5._ |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Curves** | Curve | The simpler outlines |
| **Vertices** | Integer | Vertices of each |
| **Offset** | Number | How far each was moved outward (model units) |

!!! warning "Only for outer outlines"
    The result is a little larger than the original. A hole would become too large.

A solver returns the curve it gets. To get your original back, use **Simplify** on [Geometry](geometry.md) instead.

## Example file

- [⬇ simplify.ghx](files/simplify/simplify.ghx) (Grasshopper 1)
- [⬇ simplify.ghz](files/examples_gh2/simplify/simplify.ghz) (Grasshopper 2)

??? note "Pictures from Rhino"

    === "Grasshopper 1"

        <figure class="shot" markdown>
        [![Grasshopper 1 definition with Simplify](img/simplify/simplify_canvas.webp)](img/simplify/simplify_canvas.webp){ target=_blank }
        <figcaption markdown>**Simplify** sets how far the new line may be from the old one.</figcaption>
        </figure>

        <figure class="shot" markdown>
        [![An outline and the simpler outline around it](img/simplify/simplify_rhino.webp)](img/simplify/simplify_rhino.webp){ target=_blank }
        <figcaption markdown>The simpler outline (red) has fewer points and always contains the original (black).</figcaption>
        </figure>

    === "Grasshopper 2"

        <figure class="shot" markdown>
        [![Grasshopper 2 definition with Simplify](img/simplify/gh2_simplify_canvas.webp)](img/simplify/gh2_simplify_canvas.webp){ target=_blank }
        <figcaption markdown>The same in Grasshopper 2.</figcaption>
        </figure>

        <figure class="shot" markdown>
        [![An outline and the simpler outline around it](img/simplify/gh2_simplify_rhino.webp)](img/simplify/gh2_simplify_rhino.webp){ target=_blank }
        <figcaption markdown>The same outline in Rhino.</figcaption>
        </figure>

# Simplify

Removes vertices from an outline. The original always stays inside, so nested parts do not overlap.

--8<-- "player_simplify.html"

Only for outer outlines: a hole would become too large. To get your original curve back after nesting, use **Simplify** on [Geometry](geometry.md) instead.

## Inputs { .fold }

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Curves** | Curve | list | Closed curves |
| **Simplify** | Number | item | Largest distance of a removed vertex from the new line (model units). Larger = fewer vertices. 0 = only clean. _Default: 0.5._ |

## Outputs { .fold }

| Parameter | Type | Description |
| --- | --- | --- |
| **Curves** | Curve | The simpler outlines |
| **Vertices** | Integer | Vertices of each |
| **Offset** | Number | How far each was moved outward (model units) |

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/simplify/simplify.ghx){ title="simplify.ghx" } [Grasshopper 2](files/examples_gh2/simplify/simplify.ghz){ title="simplify.ghz" }

</div>

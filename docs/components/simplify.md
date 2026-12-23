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

## Example files

- [⬇ simplify.ghx](files/simplify/simplify.ghx) (Grasshopper 1)
- [⬇ simplify.ghz](files/examples_gh2/simplify/simplify.ghz) (Grasshopper 2)

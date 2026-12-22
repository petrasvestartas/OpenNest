# Simplify

Reduces a closed curve's vertex count, auto-offsetting outward just enough that the original stays inside - so nested parts never overlap.

## Example

**Files to download:**

- [⬇ simplify.ghx](files/simplify/simplify.ghx) (Grasshopper 1)
- [⬇ simplify.ghz](files/examples_gh2/simplify/simplify.ghz) (Grasshopper 2)

![simplify — simplify](img/simplify/simplify.png)

![simplify — simplify_screenshot](img/simplify/simplify_screenshot.png)

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Curves** | Curve | list | Closed curves to simplify. |
| **Simplify** | Number | item | How far a vertex may be from the simpler line before it must be kept, in model units (Douglas-Peucker distance). Bigger = fewer vertices. The outline is then moved outward just enough to contain the original; see the Offset output. 0 = clean only. _Default: 0.5._ |

!!! warning "Only for outer outlines"
    The result is always a little larger than the original. That is right for a part outline, but a simplified *hole* would
    be larger than the real hole, and a part nested in it could overlap the edge.

If you wire the result into [Geometry](geometry.md), the solver returns the simplified curve, not your original. Wire the
original into **Attributes**, or use the **Simplify** input of Geometry, which returns the original by itself. See
[Speed and outline detail](outline_detail.md).

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Curves** | Curve | Simplified closed polylines (each GUARANTEED to contain its original). |
| **Vertices** | Integer | Vertex count of each simplified curve. |
| **Offset** | Number | The outward distance auto-applied to each curve so the original stays inside (model units). 0 = none needed. |

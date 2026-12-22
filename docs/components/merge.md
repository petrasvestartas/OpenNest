# Merge

Combines two or more OpenNest Geometry streams into one. Zoom in and use + to add inputs.

## Example

**Files to download:**

- [⬇ merge.3dm](files/merge/merge.3dm) (Rhino model)
- [⬇ merge.ghx](files/merge/merge.ghx) (Grasshopper 1)

--8<-- "wiring_merge.html"

![merge — merge_screenshot](img/merge/merge_screenshot.png)

Use it to nest groups with different settings together, for example [Rotation limits per group](geometry_srf.md#rotation-limits-per-group).

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Geometry** (G) | Generic | list | OpenNest Geometry. |
| **Geometry** (G) | Generic | list | OpenNest Geometry. |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Geometry** (G) | Generic | Merged Geometry. |

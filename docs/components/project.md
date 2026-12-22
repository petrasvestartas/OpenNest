# Project to Plane

Projects a polyline onto its best-fit plane and returns that plane.

## Example

**Files to download:**

- [⬇ project_to_plane.ghx](files/project/project_to_plane.ghx) (Grasshopper 1)
- [⬇ project_to_plane.ghz](files/examples_gh2/project/project_to_plane.ghz) (Grasshopper 2)

![project — project_to_plane](img/project/project_to_plane.png)

![project — project_to_plane_screenshot](img/project/project_to_plane_screenshot.png)

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Polyline** (P) | Curve | item | Polyline to project |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Polyline** (P) | Curve | Projected polyline |
| **Plane** (Pl) | Plane | Best-fit plane |

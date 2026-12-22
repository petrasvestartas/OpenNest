# Box Packing

Packs 3D boxes into a container.

## Example

**Files to download:**

- [⬇ box_packing.ghx](files/bin_packing/box_packing.ghx)
- [⬇ box_packing_2d.ghx](files/bin_packing/box_packing_2d.ghx)

![bin_packing — box_packing](img/bin_packing/box_packing.png)

![bin_packing — box_packing_2d](img/bin_packing/box_packing_2d.png)

![bin_packing — box_packing_2d_screenshot](img/bin_packing/box_packing_2d_screenshot.png)

![bin_packing — box_packing_screenshot](img/bin_packing/box_packing_screenshot.png)

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Con** (C) | Geometry | list | Containers; their bounding boxes are filled one after the other |
| **Geo** (G) | Geometry | list | Objects to pack, by their bounding boxes |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Geo** (G) | Geometry | Packed geometry |
| **Tra** (T) | Transform | Packing transforms |

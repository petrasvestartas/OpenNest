# Box Packing

Packs 3D boxes into one or more containers.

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
| **Geo** (G) | Geometry | The packed bounding **boxes**, not your objects |
| **Tra** (T) | Transform | One transform per object. Apply it to your own geometry with the Transform component of Grasshopper. |

## How it packs

- Every object is packed as its bounding box in world X, Y and Z.
- Boxes stay upright. They may only turn by 90 degrees about the vertical axis.
- The first container is filled first; the next one takes what is left.
- Boxes that fit nowhere stay where they are, and the component shows a warning with their number.

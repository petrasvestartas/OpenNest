# Pack Objects

Lays objects out in a row, orienting each from 3D to 2D with a chosen spacing.

## Example

**Files to download:**

- [⬇ pack_objects.ghx](files/pack/pack_objects.ghx) (Grasshopper 1)
- [⬇ pack_objects.ghz](files/examples_gh2/pack/pack_objects.ghz) (Grasshopper 2)

![pack — pack_objects](img/pack/pack_objects.png)

![pack — pack_objects_screenshot](img/pack/pack_objects_screenshot.png)

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Geo** (G) | Geometry | tree | Objects to pack |
| **Plane** (P) | Plane | tree | Plane of each object, one per object in matching branches; it is laid flat onto XY |
| **X** | Number | item | Offset Distance, negative number will not include bbox _Default: 1._ |
| **Y** | Number | item | Offset Distance, negative number will not include bbox _Default: 1._ |
| **tolerance** (t) | Number | item | 0 = keep the orientation. Any other value turns objects by 90 degrees where needed so that their long side lies along X. _Default: 0._ |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Geo** (G) | Geometry | Packed objects |
| **Transformation** (T) | Transform | Transform applied to each object |

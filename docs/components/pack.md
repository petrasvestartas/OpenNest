# Pack Objects

Lays objects out in a row, orienting each from 3D to 2D with a chosen spacing.

## Example

**Files to download:**

- [⬇ pack_objects.ghx](files/pack/pack_objects.ghx) (Grasshopper 1)
- [⬇ pack_objects.ghz](files/examples_gh2/pack/pack_objects.ghz) (Grasshopper 2)

![pack — pack_objects](img/pack/pack_objects.png)

![pack — pack_objects_screenshot](img/pack/pack_objects_screenshot.png)

Each data-tree branch becomes one row. Every branch needs as many planes as objects.

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Geo** (G) | Geometry | tree | Objects to pack |
| **Plane** (P) | Plane | tree | Plane of each object, one per object in matching branches; it is laid flat onto XY |
| **X** | Number | item | Gap between neighbours in a row. Negative = fixed step of this length, whatever the size of the objects. _Default: 1._ |
| **Y** | Number | item | Distance from one row to the next, measured start to start. The height of the objects is **not** added, so use a value larger than your tallest object. _Default: 1._ |
| **tolerance** (t) | Number | item | 0 = keep the orientation. Above 0 = try turns in steps of t radians (0.01 or more; 0.0175 is 1 degree) and keep the one with the smallest bounding rectangle, long side along X. _Default: 0._ |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Geo** (G) | Geometry | Packed objects |
| **Transformation** (T) | Transform | Transform applied to each object |

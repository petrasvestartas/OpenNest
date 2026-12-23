# Pack Objects

Lays objects flat in rows, one row per branch.

--8<-- "player_pack_objects.html"

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Geo** (G) | Geometry | tree | The objects |
| **Plane** (P) | Plane | tree | One plane per object, in the same branches. It is laid onto XY. |
| **X** | Number | item | Gap between neighbours. Negative = fixed step, whatever the size. _Default: 1._ |
| **Y** | Number | item | Distance from row to row, start to start: larger than your tallest object. _Default: 1._ |
| **tolerance** (t) | Number | item | 0 = keep the direction. Above 0 = turn in steps of t radians (0.0175 is 1 degree, at least 0.01) to the smallest rectangle. _Default: 0._ |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Geo** (G) | Geometry | The objects, flat |
| **Transformation** (T) | Transform | The move of each object |

## Example files

- [⬇ small_pack_objects.ghx](files/pack/small_pack_objects.ghx) (Grasshopper 1), the example above
- [⬇ small_pack_objects.ghz](files/examples_gh2/pack/small_pack_objects.ghz) (Grasshopper 2), the example above
- [⬇ pack_objects.ghx](files/pack/pack_objects.ghx) (Grasshopper 1), the whole example
- [⬇ pack_objects.ghz](files/examples_gh2/pack/pack_objects.ghz) (Grasshopper 2), the whole example

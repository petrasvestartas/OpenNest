# Pack Objects

Lays objects flat in rows, one row per branch.

--8<-- "player_pack_objects.html"

## Inputs { .fold }

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Geo** (G) | Geometry | tree | The objects |
| **Plane** (P) | Plane | tree | One plane per object, in the same branches. It is laid onto XY. |
| **X** | Number | item | Gap between neighbours. Negative = fixed step, whatever the size. _Default: 1._ |
| **Y** | Number | item | Distance from row to row, start to start: larger than your tallest object. _Default: 1._ |
| **tolerance** (t) | Number | item | 0 = keep the direction. Above 0 = turn in steps of t radians (0.0175 is 1 degree, at least 0.01) to the smallest rectangle. _Default: 0._ |

## Outputs { .fold }

| Parameter | Type | Description |
| --- | --- | --- |
| **Geo** (G) | Geometry | The objects, flat |
| **Transformation** (T) | Transform | The move of each object |

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/pack/small_pack_objects.ghx){ title="small_pack_objects.ghx" } [Grasshopper 2](files/examples_gh2/pack/small_pack_objects.ghz){ title="small_pack_objects.ghz" }

<b>Larger example</b> [Grasshopper 1](files/pack/pack_objects.ghx){ title="pack_objects.ghx" } [Grasshopper 2](files/examples_gh2/pack/pack_objects.ghz){ title="pack_objects.ghz" }

</div>

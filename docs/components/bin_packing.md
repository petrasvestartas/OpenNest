# Box Packing

Packs boxes into containers, one container after the other.

--8<-- "player_box_packing.html"

Boxes stay upright and turn only by 90 degrees. What fits nowhere stays where it is, with a warning.

## Inputs { .fold }

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Con** (C) | Geometry | list | Containers, taken as bounding boxes |
| **Geo** (G) | Geometry | list | Objects, taken as bounding boxes in world X, Y, Z |

## Outputs { .fold }

| Parameter | Type | Description |
| --- | --- | --- |
| **Geo** (G) | Geometry | The packed **boxes**, not your objects |
| **Tra** (T) | Transform | One per object: apply it to your own geometry with Transform |

Boxes stay upright and turn only by 90 degrees. What fits nowhere stays where it is, with a warning.

## Flat parts { .fold }

--8<-- "player_box_packing_2d.html"

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/bin_packing/box_packing.ghx){ title="box_packing.ghx" } [Grasshopper 2](files/examples_gh2/bin_packing/box_packing.ghz){ title="box_packing.ghz" }

<b>Flat parts</b> [Grasshopper 1](files/bin_packing/small_box_packing_2d.ghx){ title="small_box_packing_2d.ghx" } [Grasshopper 2](files/examples_gh2/bin_packing/small_box_packing_2d.ghz){ title="small_box_packing_2d.ghz" } [Larger, Grasshopper 1](files/bin_packing/box_packing_2d.ghx){ title="box_packing_2d.ghx" }

</div>

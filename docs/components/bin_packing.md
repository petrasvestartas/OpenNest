# Box Packing

Packs boxes into containers, one container after the other.

--8<-- "player_box_packing.html"

--8<-- "player_box_packing_2d.html"

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Con** (C) | Geometry | list | Containers, taken as bounding boxes |
| **Geo** (G) | Geometry | list | Objects, taken as bounding boxes in world X, Y, Z |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Geo** (G) | Geometry | The packed **boxes**, not your objects |
| **Tra** (T) | Transform | One per object: apply it to your own geometry with Transform |

Boxes stay upright and turn only by 90 degrees. What fits nowhere stays where it is, with a warning.

## Example files

- [⬇ box_packing.ghx](files/bin_packing/box_packing.ghx) (Grasshopper 1)
- [⬇ box_packing.ghz](files/examples_gh2/bin_packing/box_packing.ghz) (Grasshopper 2)
- [⬇ small_box_packing_2d.ghx](files/bin_packing/small_box_packing_2d.ghx) (Grasshopper 1), the example above
- [⬇ small_box_packing_2d.ghz](files/examples_gh2/bin_packing/small_box_packing_2d.ghz) (Grasshopper 2), the example above
- [⬇ box_packing_2d.ghx](files/bin_packing/box_packing_2d.ghx) (Grasshopper 1), the whole example

<figure class="shot" markdown>
[![Boxes packed in a large box, in Rhino](img/bin_packing/box_packing_rhino.webp)](img/bin_packing/box_packing_rhino.webp){ target=_blank }
<figcaption markdown>The boxes in Rhino.</figcaption>
</figure>

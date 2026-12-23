# Region Slits

Cuts slits where plates cross, so that they slide together.

--8<-- "player_region_slits.html"

## Inputs { .fold }

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Regions** (R) | Curve | list | Planar closed curves |
| **Width** (W) | Number | item | Width of the slits: the thickness of your plates. _Default: 0._ |
| **Gap** (G) | Number | item | Extra length where two slits meet. _Default: 0._ |

## Outputs { .fold }

| Parameter | Type | Description |
| --- | --- | --- |
| **Regions** (R) | Surface | Plates with slits |
| **Topology** (T) | Integer | Which plates cross |

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/region_slits/region_slits.ghx){ title="region_slits.ghx" } [Grasshopper 2](files/examples_gh2/region_slits/region_slits.ghz){ title="region_slits.ghz" }

</div>

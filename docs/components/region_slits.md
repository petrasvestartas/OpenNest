# Region Slits

Cuts slits where plates cross, so that they slide together.

--8<-- "player_region_slits.html"

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Regions** (R) | Curve | list | Planar closed curves |
| **Width** (W) | Number | item | Width of the slits: the thickness of your plates. _Default: 0._ |
| **Gap** (G) | Number | item | Extra length where two slits meet. _Default: 0._ |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Regions** (R) | Surface | Plates with slits |
| **Topology** (T) | Integer | Which plates cross |

## Example files

- [⬇ region_slits.ghx](files/region_slits/region_slits.ghx) (Grasshopper 1)
- [⬇ region_slits.ghz](files/examples_gh2/region_slits/region_slits.ghz) (Grasshopper 2)

<figure class="shot" markdown>
[![Two crossing plates with a slit in each](img/region_slits/region_slits_rhino.webp)](img/region_slits/region_slits_rhino.webp){ target=_blank }
<figcaption markdown>The two plates in Rhino.</figcaption>
</figure>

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

## Example file

- [⬇ region_slits.ghx](files/region_slits/region_slits.ghx) (Grasshopper 1)
- [⬇ region_slits.ghz](files/examples_gh2/region_slits/region_slits.ghz) (Grasshopper 2)

??? note "Pictures from Rhino"

    === "Grasshopper 1"

        <figure class="shot" markdown>
        [![Grasshopper 1 definition with Region Slits](img/region_slits/region_slits_canvas.webp)](img/region_slits/region_slits_canvas.webp){ target=_blank }
        <figcaption markdown>Two regions go in, with a **Width** and a **Gap**.</figcaption>
        </figure>

        <figure class="shot" markdown>
        [![Two crossing plates with a slit in each](img/region_slits/region_slits_rhino.webp)](img/region_slits/region_slits_rhino.webp){ target=_blank }
        <figcaption markdown>Both plates have a slit where they meet, so they slide into each other.</figcaption>
        </figure>

    === "Grasshopper 2"

        <figure class="shot" markdown>
        [![Grasshopper 2 definition with Region Slits](img/region_slits/gh2_region_slits_canvas.webp)](img/region_slits/gh2_region_slits_canvas.webp){ target=_blank }
        <figcaption markdown>The same in Grasshopper 2.</figcaption>
        </figure>

        <figure class="shot" markdown>
        [![Two crossing plates with a slit in each](img/region_slits/gh2_region_slits_rhino.webp)](img/region_slits/gh2_region_slits_rhino.webp){ target=_blank }
        <figcaption markdown>The same plates in Rhino.</figcaption>
        </figure>

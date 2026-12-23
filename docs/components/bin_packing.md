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

## Example file

- [⬇ box_packing.ghx](files/bin_packing/box_packing.ghx) (Grasshopper 1)
- [⬇ box_packing_2d.ghx](files/bin_packing/box_packing_2d.ghx) (Grasshopper 1)

??? note "Pictures from Rhino"

    <figure class="shot" markdown>
    [![Grasshopper 1 definition with Box Packing](img/bin_packing/box_packing_canvas.webp)](img/bin_packing/box_packing_canvas.webp){ target=_blank }
    <figcaption markdown>**Con** is the container, **Geo** holds the boxes.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![Boxes packed in a large box](img/bin_packing/box_packing_rhino.webp)](img/bin_packing/box_packing_rhino.webp){ target=_blank }
    <figcaption markdown>The boxes in the container (outline).</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![Grasshopper 1 definition with Box Packing for flat parts](img/bin_packing/box_packing_2d_canvas.webp)](img/bin_packing/box_packing_2d_canvas.webp){ target=_blank }
    <figcaption markdown>The second file packs flat rectangles: they are boxes with almost no height.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![Rectangles packed in containers](img/bin_packing/box_packing_2d_rhino.webp)](img/bin_packing/box_packing_2d_rhino.webp){ target=_blank }
    <figcaption markdown>The rectangles in their containers.</figcaption>
    </figure>

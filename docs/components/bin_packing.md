# Box Packing

Packs 3D boxes into one or more containers.

## Example

**Files to download:**

- [⬇ box_packing.ghx](files/bin_packing/box_packing.ghx) (Grasshopper 1)
- [⬇ box_packing_2d.ghx](files/bin_packing/box_packing_2d.ghx) (Grasshopper 1)

<figure class="shot" markdown>
[![Grasshopper 1 definition with Box Packing](img/bin_packing/box_packing_canvas.webp)](img/bin_packing/box_packing_canvas.webp){ target=_blank }
<figcaption markdown>**Con** is the container, **Geo** holds the boxes. Click a picture to see it in full size.</figcaption>
</figure>

<figure class="shot" markdown>
[![Coloured boxes packed in a large box](img/bin_packing/box_packing_rhino.webp)](img/bin_packing/box_packing_rhino.webp){ target=_blank }
<figcaption markdown>The boxes in the container (outline).</figcaption>
</figure>

<figure class="shot" markdown>
[![Grasshopper 1 definition with Box Packing for flat parts](img/bin_packing/box_packing_2d_canvas.webp)](img/bin_packing/box_packing_2d_canvas.webp){ target=_blank }
<figcaption markdown>The second file packs flat rectangles: they are boxes with almost no height.</figcaption>
</figure>

<figure class="shot" markdown>
[![Coloured rectangles packed in containers](img/bin_packing/box_packing_2d_rhino.webp)](img/bin_packing/box_packing_2d_rhino.webp){ target=_blank }
<figcaption markdown>The rectangles in their containers.</figcaption>
</figure>

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Con** (C) | Geometry | list | Containers; their bounding boxes are filled one after the other |
| **Geo** (G) | Geometry | list | Objects to pack, by their bounding boxes |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Geo** (G) | Geometry | The packed bounding **boxes**, not your objects |
| **Tra** (T) | Transform | One transform per object. Apply it to your own geometry with the Transform component of Grasshopper. |

## How it packs

- Every object is packed as its bounding box in world X, Y and Z.
- Boxes stay upright. They may only turn by 90 degrees about the vertical axis.
- The first container is filled first; the next one takes what is left.
- Boxes that fit nowhere stay where they are, and the component shows a warning with their number.

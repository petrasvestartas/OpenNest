# Bounding Box Edges

Gives the two base edges of the bounding box, for example for dimensions.

--8<-- "player_bounding_box_edges.html"

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **G** (Geo) | Geometry | item | Any object |
| **P** (Plane) | Plane | item | Direction of the box. Empty = world axes. |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **L0** (Line0) | Line | First edge |
| **L1** (Line1) | Line | Second edge |
| **D0** (Dist0) | Number | Length of the first edge |
| **D1** (Dist1) | Number | Length of the second edge |
| **B** (Box) | Box | The box |

## Example file

- [⬇ bounding_box_edges.ghx](files/bbox_edges/bounding_box_edges.ghx) (Grasshopper 1)

??? note "Pictures from Rhino"

    <figure class="shot" markdown>
    [![Grasshopper 1 definition with Bounding Box Edges](img/bbox_edges/bounding_box_edges_canvas.webp)](img/bbox_edges/bounding_box_edges_canvas.webp){ target=_blank }
    <figcaption markdown>An object goes in; without **P** the box follows the world axes.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![A block in its bounding box with two coloured edges](img/bbox_edges/bounding_box_edges_rhino.webp)](img/bbox_edges/bounding_box_edges_rhino.webp){ target=_blank }
    <figcaption markdown>The object, its box (thin lines) and the two measured edges **L0** and **L1** (red).</figcaption>
    </figure>

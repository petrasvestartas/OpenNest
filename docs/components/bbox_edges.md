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

## Example files

- [⬇ bounding_box_edges.ghx](files/bbox_edges/bounding_box_edges.ghx) (Grasshopper 1)

<figure class="shot" markdown>
[![A block in its bounding box with two pink edges](img/bbox_edges/bounding_box_edges_rhino.webp)](img/bbox_edges/bounding_box_edges_rhino.webp){ target=_blank }
<figcaption markdown>The object, its box and the two edges in Rhino.</figcaption>
</figure>

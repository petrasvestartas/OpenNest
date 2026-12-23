# Bounding Box Edges

Gives the two base edges of the bounding box, for example for dimensions. Grasshopper 1 only.

--8<-- "player_bounding_box_edges.html"

## Inputs { .fold }

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **G** (Geo) | Geometry | item | Any object |
| **P** (Plane) | Plane | item | Direction of the box. Empty = world axes. |

## Outputs { .fold }

| Parameter | Type | Description |
| --- | --- | --- |
| **L0** (Line0) | Line | First edge |
| **L1** (Line1) | Line | Second edge |
| **D0** (Dist0) | Number | Length of the first edge |
| **D1** (Dist1) | Number | Length of the second edge |
| **B** (Box) | Box | The box |

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/bbox_edges/bounding_box_edges.ghx){ title="bounding_box_edges.ghx" }

</div>

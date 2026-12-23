# Bounding Box Edges

Returns the two base edges and their lengths for an object's oriented bounding box.

## Example

**Files to download:**

- [⬇ bounding_box_edges.ghx](files/bbox_edges/bounding_box_edges.ghx) (Grasshopper 1)

<figure class="shot" markdown>
[![Grasshopper 1 definition with Bounding Box Edges](img/bbox_edges/bounding_box_edges_canvas.webp)](img/bbox_edges/bounding_box_edges_canvas.webp){ target=_blank }
<figcaption markdown>An object goes in; without **P** the box follows the world axes. Click a picture to see it in full size.</figcaption>
</figure>

<figure class="shot" markdown>
[![A block in its bounding box with two coloured edges](img/bbox_edges/bounding_box_edges_rhino.webp)](img/bbox_edges/bounding_box_edges_rhino.webp){ target=_blank }
<figcaption markdown>The object (blue), its box (thin lines) and the two edges **L0** (red) and **L1** (dark blue).</figcaption>
</figure>

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **G** (Geo) | Geometry | item | Geometry to bound |
| **P** (Plane) | Plane | item | Plane the box is aligned to. Empty = world axes. |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **L0** (Line0) | Line | First bounding box base edge |
| **L1** (Line1) | Line | Second bounding box base edge |
| **D0** (Dist0) | Number | Length of the first base edge |
| **D1** (Dist1) | Number | Length of the second base edge |
| **B** (Box) | Box | Oriented bounding box |

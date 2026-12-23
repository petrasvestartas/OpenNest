# Merge

Combines two or more OpenNest Geometry streams into one. Zoom in and use + to add inputs.

## Example

**Files to download:**

- [⬇ merge.3dm](files/merge/merge.3dm) (Rhino model)
- [⬇ merge.ghx](files/merge/merge.ghx) (Grasshopper 1)
- [⬇ rotation_per_part.ghx](files/geometry_srf/rotation_per_part.ghx) (Grasshopper 1), explained in [Rotation limits per group](geometry_srf.md#example-three-groups)

<figure class="shot" markdown>
[![Grasshopper 1 definition with two Geometry (Rhino) components, Merge and OpenNest2](img/merge/merge_canvas.webp)](img/merge/merge_canvas.webp){ target=_blank }
<figcaption markdown>Open the Rhino model first. Two Geometry (Rhino) components with different **Layer** and **Copies** go through Merge into one solver. Click a picture to see it in full size.</figcaption>
</figure>

<figure class="shot" markdown>
[![Parts of both groups nested on one sheet](img/merge/merge_rhino.webp)](img/merge/merge_rhino.webp){ target=_blank }
<figcaption markdown>Parts of both groups share one sheet. The sheet goes on to the right.</figcaption>
</figure>

Use it to nest groups with different settings together, for example [Rotation limits per group](geometry_srf.md#rotation-limits-per-group).

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Geometry** (G) | Generic | list | OpenNest Geometry. |
| **Geometry** (G) | Generic | list | OpenNest Geometry. |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Geometry** (G) | Generic | Merged Geometry. |

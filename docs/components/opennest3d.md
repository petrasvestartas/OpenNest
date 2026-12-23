# OpenNest3D

Packs meshes into a box, for example the build volume of a 3D printer. Grasshopper 1 only.

--8<-- "nest_3d.html"

The solver divides the box into voxels and places the parts one by one, largest first, as low as it can. Parts turn in
steps of 90 degrees only.

## Example

**Files to download:**

- [⬇ opennest3d.ghx](files/opennest3d/opennest3d.ghx) (Grasshopper 1)

Set **Run** to true to start.

<figure class="shot" markdown>
[![Grasshopper 1 definition with OpenNest3D](img/opennest3d/opennest3d_canvas.webp)](img/opennest3d/opennest3d_canvas.webp){ target=_blank }
<figcaption markdown>Four meshes and a box go in. The panel **Quantities** says how many copies of each mesh to pack. Click a picture to see it in full size.</figcaption>
</figure>

<figure class="shot" markdown>
[![Blocks, cylinders and spheres packed at the bottom of a box](img/opennest3d/opennest3d_rhino.webp)](img/opennest3d/opennest3d_rhino.webp){ target=_blank }
<figcaption markdown>16 parts at the bottom of the box. **Clearance** keeps them apart.</figcaption>
</figure>

The same engine from code: [C++](../api/cpp/11_nest_3d.md), [C#](../api/csharp/11_nest_3d.md).

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Parts** | Mesh | list | Meshes to pack. Invalid meshes are skipped with a warning. |
| **Container** | Box | item | The box to fill. Its Z direction is up. |
| **Resolution** | Integer | item | Voxels along the longest side of the box. Higher is finer and slower. _Default: 48._ |
| **Orientations** | Integer | item | Orientations tried per part: 1 as modelled, 4 turns about Z, 6 one per face, 24 all right angles. _Default: 1._ |
| **Height Penalty** | Number | item | How strongly parts are kept low. Zero or less uses the default. _Default: 1e8._ |
| **Quantities** | Integer | list | Copies per part. _Default: 1 each._ |
| **Run** | Boolean | item | True solves. Grasshopper waits until the solve is done. _Default: false._ |
| **Clearance** | Number | item | Smallest gap between parts and to the walls, in model units, rounded up to whole voxels. _Default: 0._ |

## Outputs

One entry per copy.

| Parameter | Type | Description |
| --- | --- | --- |
| **Placed** | Mesh | The meshes at their place in the box |
| **Transform** | Transform | Transform of each copy |
| **Container** | Integer | `0` if the copy was placed, `-1` if it did not fit |
| **Part Index** | Integer | Which input mesh the copy comes from |

!!! tip "Resolution and time"
    One voxel is the longest side of the box divided by **Resolution**. Start with 24 to 48 and few orientations. In code
    example 11 (20 parts, 24 orientations), going from 40 to 50 voxels made the run many times slower.

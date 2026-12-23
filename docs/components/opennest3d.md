# OpenNest3D

Packs meshes into a box, for example the build volume of a 3D printer. Grasshopper 1 only.

## How it works

--8<-- "solver_voxels.html"

Largest part first, each one as low as possible, then close to the others. Nothing moves afterwards.

## Try it

--8<-- "solver_pack3d.html"

**Good for**

- any closed mesh, also hollow or notched
- a low pile
- a result in seconds

**Less good for**

- odd angles: parts turn by 90 degrees only
- tight gaps: round and slanted parts can lie up to about one voxel further apart
- the last bit of height: one pass, no search

??? note "Details"
    - One voxel is the longest side of the box divided by **Resolution**. Every voxel a part enters is kept free, so parts never overlap.
    - All positions are checked at once with a fast Fourier transform.
    - **From code:** [C++](../api/cpp/11_nest_3d.md), [C#](../api/csharp/11_nest_3d.md).

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Parts** | Mesh | list | Meshes to pack. Invalid meshes are skipped with a warning. |
| **Container** | Box | item | The box to fill. Its Z direction is up. |
| **Resolution** | Integer | item | Voxels along the longest side of the box. Start with 24 to 48; finer gets much slower. _Default: 48._ |
| **Orientations** | Integer | item | Orientations tried per part: 1 as modelled, 4 turns about Z, 6 one per face, 24 all right angles. _Default: 1._ |
| **Height Penalty** | Number | item | How strongly parts are kept low. Zero or less uses the default. _Default: 1e8._ |
| **Quantities** | Integer | list | Copies per part. _Default: 1 each._ |
| **Run** | Boolean | item | True solves. Grasshopper waits until the solve is done. _Default: false._ |
| **Clearance** | Number | item | Smallest distance between parts and to the walls, in model units. 0 = parts may touch, but never overlap. The real gap can be up to about one voxel larger. _Default: 0._ |

## Outputs

One entry per copy.

| Parameter | Type | Description |
| --- | --- | --- |
| **Placed** | Mesh | The meshes at their place in the box |
| **Transform** | Transform | Transform of each copy |
| **Container** | Integer | `0` if the copy was placed, `-1` if it did not fit |
| **Part Index** | Integer | Which input mesh the copy comes from |

## Example

--8<-- "player_opennest3d.html"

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

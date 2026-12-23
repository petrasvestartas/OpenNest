# OpenNest3D

Packs meshes into a box, for example the build volume of a 3D printer. Grasshopper 1 only.

--8<-- "nest_3d.html"

| Good at | Weak at |
| --- | --- |
| Any mesh, also hollow or notched ones | Parts turn in steps of 90 degrees only |
| Checking every position in the box, not only a few | The result is as coarse as the voxels |
| A flat, low pile | One pass: the parts are placed once and nothing is improved afterwards |

## Example

<!-- player:opennest3d -->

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

## How it works

1. **Cut into cubes.** The box is divided into small cubes, the **voxels**: **Resolution** of them along its longest side. Every part
   becomes a set of voxels too. A voxel belongs to the part if its middle lies inside the part.
2. **Largest first.** The parts are placed one by one, in the order of their volume.
3. **All positions at once.** For a part and an angle, the solver counts for every position in the box how many voxels would be used
   twice. A trick from signal processing, the fast Fourier transform, gives all these numbers in one step. Positions with the count 0 are free.
4. **Low, then close.** Of all free positions and angles it takes the lowest one. Between equally low ones, the one closest to the parts
   and walls that are already there wins. **Height Penalty** sets how much height counts against closeness.
5. The part stays there, and the next one follows.

--8<-- "solver_voxels.html"

!!! warning "Round and slanted parts need a clearance"
    The solver only sees the voxels, and they follow a round or slanted side in steps. With **Clearance** 0 such parts can lie a
    little in each other: up to 0.7 voxels in our test with discs and wedges. With a clearance above 0 there was no overlap, but the
    real gap was up to about half a voxel smaller than asked for. To be safe, set **Clearance** to the gap you want plus one voxel.
    Boxes that line up with the voxels are exact.

### Try it

--8<-- "solver_pack3d.html"

- Try **Resolution** 16 and then 48. Finer voxels let the parts lie closer, and it takes longer.
- Try **Orientations** 1 and then 24. More angles often give a lower pile.
- Move the slider to see the order: large parts first, small ones fill the gaps.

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
| **Clearance** | Number | item | Gap between parts and to the walls, in model units, rounded up to whole voxels. The real gap can be up to about one voxel smaller, see the [warning](#how-it-works). _Default: 0._ |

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

# OpenNest3D

Packs meshes into a box, for example the build volume of a 3D printer. Grasshopper 1 only.

--8<-- "player_opennest3d.html"

## Inputs { .fold }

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

## Outputs { .fold }

One entry per copy.

| Parameter | Type | Description |
| --- | --- | --- |
| **Placed** | Mesh | The meshes at their place in the box |
| **Transform** | Transform | Transform of each copy |
| **Container** | Integer | `0` if the copy was placed, `-1` if it did not fit |
| **Part Index** | Integer | Which input mesh the copy comes from |

## Good to know { .fold }

- Works with any closed mesh, also hollow or notched. Parts turn by 90 degrees only.
- One voxel is the longest side of the box divided by **Resolution**. Parts never overlap; round and slanted parts can lie up to about one voxel further apart.
- Largest part first, each one as low as possible. Nothing moves afterwards.
- **From code:** [C++](../api/cpp/11_nest_3d.md), [C#](../api/csharp/11_nest_3d.md).

## How it works { .fold }

--8<-- "solver_voxels.html"

Try it with other settings:

--8<-- "solver_pack3d.html"

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/opennest3d/small_opennest3d.ghx){ title="small_opennest3d.ghx" }

<b>Larger example</b> [Grasshopper 1](files/opennest3d/opennest3d.ghx){ title="opennest3d.ghx" }

</div>

# Grasshopper 2

OpenNest runs in **Grasshopper 2** — the new node editor of **Rhino 9**. It does not run in Rhino 8. Most components
work as in [Grasshopper 1](grasshopper1.md), so the same component tutorials apply — **Nesting** ([OpenNest2](opennest2.md), [OpenNest1](opennest1.md),
[OpenNestCollision](opennest_collision.md), [OpenNestConstructive](opennest_constructive.md)), **Geometry & sheets**, and **Utilities** (see the navigation).

<figure class="shot" markdown>
[![Rhino 9 with a nested sheet on the left and the OpenNest2 definition in Grasshopper 2 on the right](img/grasshopper2/opennest2_workspace.webp)](img/grasshopper2/opennest2_workspace.webp){ target=_blank }
<figcaption markdown>OpenNest2 in Grasshopper 2. The components are in the tab **OpenNest**. Click a picture to see it in full size.</figcaption>
</figure>

<figure class="shot" markdown>
[![Rhino 9 with nested curved parts on the left and the OpenNestCollision definition in Grasshopper 2 on the right](img/grasshopper2/opennest_collision_workspace.webp)](img/grasshopper2/opennest_collision_workspace.webp){ target=_blank }
<figcaption markdown>OpenNestCollision in Grasshopper 2.</figcaption>
</figure>

## Differences from Grasshopper 1

- There is no Bounding Box Edges or OpenNest3D component.
- OpenNest2, OpenNestCollision and OpenNestConstructive take one Sheets and one Geometry object. There are no batches.
- The options of these three are in the input panel of the component, not on the component itself. They are
  saved in the file. A line from **Nest Options** wins over the same option there. An option you change applies to the next run.
- They do not solve again when an input changes: switch **Run** off and on. Off clears the result.
  ESC stops the solver and keeps the best layout so far.
- The **Sheet Txt** output stays empty.
- OpenNest1 takes curves only, not surfaces, and its **Run** input is true by default. Every curve is its own part, so
  parts cannot have holes. It always simplifies the outlines, in steps of 1 % of the overall size of the input: use
  OpenNest2 for tight fits.
- Geometry takes curves only; its first input is called **Parts**. For surfaces use Geometry (Surfaces), which puts all
  of them in one Geometry object.
- **Rotations** on Geometry is 0 by default, which means no limit. In Grasshopper 1 you leave the input empty. This matters
  for [parts longer than the sheet](long_parts.md).
- Geometry and Geometry (Surfaces): **Simplify** is 0 by default (keep all vertices), in Grasshopper 1 it is -100.
- Sheets (Surfaces): **Copies** is 100 by default, and there is no **Rows** input.
- The order of some inputs differs. In OpenNest2 and OpenNestCollision, **Iterations** comes before **Options**; in OpenNestConstructive, **Seconds** does.
- Region Slits has no Topology output.
- Transform Object moves an object once each time **Run** turns true, right after the solution. One Undo takes it back.

## Open Grasshopper 1 files

Grasshopper 2 can open `.gh` and `.ghx` files. The OpenNest components are replaced by their Grasshopper 2 versions, and the
wires stay connected. Check these points afterwards:

- Options that were set on the component are not taken over. Set them again in the input panel.
- The **Rows** wire of Sheets (Surfaces) is lost.
- Components that Grasshopper 2 does not have (see above) are not replaced.

## Installation (Rhino 9)

Install OpenNest with the Package Manager of Rhino 9 and restart Rhino.

**Windows:** the OpenNest tab is there in Grasshopper 1 and in Grasshopper 2. Nothing has to be loaded by hand since release
2.97. If you loaded `opennest_gh2.rhp` by hand for an older release, remove that entry in the plug-in window of
Grasshopper 2.

**Mac, and releases up to 2.96:** the Grasshopper 2 files are in the folder `grasshopper2` of the package. Load them once
by hand:

1. Open Grasshopper 2 and its window for plug-ins.
2. Choose the file `opennest_gh2.rhp` in the folder `grasshopper2`.
3. Restart Rhino. The OpenNest tab appears.

Leave the file in its folder: it needs the files next to it.

![Install step 0](../assets/install_0.png)

![Install step 1](../assets/install_1.png)

![Install step 2](../assets/install_2.png)

![Install step 3](../assets/install_3.png)

Do not load the file with the Plug-in Manager of Rhino. The packages for Rhino 8 do not contain Grasshopper 2 files.

## Example files

[Download the Grasshopper 2 examples (.zip)](files/opennestexamplesgh2.zip){ .md-button .md-button--primary }

Unzip and open the example definitions in Grasshopper 2 (Rhino 9). Single files are listed on
[Example files](example_files.md).

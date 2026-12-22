# Grasshopper 2

OpenNest runs in **Grasshopper 2** — the new node editor shipped in **Rhino 9 WIP**. Most components
work as in [Grasshopper 1](grasshopper1.md), so the same component tutorials apply — **Nesting** ([OpenNest2](opennest2.md), [OpenNest1](opennest1.md),
[OpenNestCollision](opennest_collision.md)), **Geometry & sheets**, and **Utilities** (see the navigation).

![OpenNest2 nesting in Grasshopper 2](../assets/opennest2.png)

![OpenNestCollision nesting in Grasshopper 2](../assets/opennest_collsions.png)

## Differences from Grasshopper 1

- There is no Bounding Box Edges, OpenNest3D or OpenNest Constructive component.
- OpenNest2 and OpenNestCollision take one Sheets and one Geometry object. The **Batch** option is shown but has no effect.
- OpenNest2 and OpenNestCollision do not solve again when an input changes: switch **Run** off and on. Off clears the result.
- The **Sheet Txt** output stays empty.
- OpenNest1 takes curves only, not surfaces, and its **Run** input is true by default. Every curve is its own part, so
  parts cannot have holes. It always simplifies the outlines, in steps of 1 % of the overall size of the input: use
  OpenNest2 for tight fits.
- Geometry takes curves only; its first input is called **Parts**. For surfaces use Geometry (Surfaces), which puts all
  of them in one Geometry object.
- Geometry and Geometry (Surfaces): **Simplify** is 0 by default (keep all vertices), in Grasshopper 1 it is -100.
- Sheets also accepts closed curves that are not polylines, and turns them into polylines.
- Sheets (Surfaces): **Copies** is 100 by default, there is no **Rows** input, and curved edges are accepted.
- The order of some inputs differs. In OpenNest2 and OpenNestCollision, **Iterations** comes before **Options**.
- Region Slits has no Topology output.

## Installation (Rhino 9 WIP)

Grasshopper 2 is available only on Rhino 9 WIP, and you need to install it manually. But when you install
OpenNest through the package manager, you need to manually load the `opennest_gh2.rhp` file from the Plug-ins —
you can find this file by searching on your PC (I use the [Everything](https://www.voidtools.com/) tool):

![Install step 0](../assets/install_0.png)

![Install step 1](../assets/install_1.png)

![Install step 2](../assets/install_2.png)

![Install step 3](../assets/install_3.png)

The Package Manager auto-installs the Grasshopper 1 components and the `OpenNest` Rhino command (on Rhino 8 and
Rhino 9). The Grasshopper 2 plug-in ships in the package's `grasshopper2/` subfolder as a manual-load `.rhp`
(loading it through Rhino's Plug-in Manager is not supported — load it from inside Grasshopper 2 as shown above).

## Example files

[Download the Grasshopper 2 examples (.zip)](files/opennestexamplesgh2.zip){ .md-button .md-button--primary }

Unzip and open the example definitions in Grasshopper 2 (Rhino 9 WIP). Single files are listed on
[Example files](example_files.md).

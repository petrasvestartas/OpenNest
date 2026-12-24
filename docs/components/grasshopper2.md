# Grasshopper 2

The new editor of Rhino 9. The components work as in Grasshopper 1, with these differences. [Install](../install.md)

<figure class="shot" markdown>
[![Screenshot of Grasshopper 2: definition with Sheets, Geometry and OpenNest2](img/opennest2/capture_gh2_canvas.webp)](img/opennest2/capture_gh2_canvas.webp){ target=_blank }
</figure>

- **Options** are in the input panel of the solver. A line from **Nest Options** wins over the same option there.
- **Run:** switch it off and on after a change. Off clears the result, ESC keeps the best layout so far.
- **Rotations** on Geometry: 0 = no limit. In Grasshopper 1 you leave the input empty; 0 works too.
- There is no Bounding Box Edges and no OpenNest3D.

## More differences { .fold }

- **Sheet Txt** stays empty.
- OpenNest1 takes curves only, and its **Run** is true by default. Every curve is its own part, so parts cannot have holes.
- Geometry takes curves only; its first input is called **Parts**. For surfaces use Geometry (Surfaces), which puts all of them in one Geometry object.
- Geometry and Geometry (Surfaces): **Simplify** is 0 by default (keep all vertices), in Grasshopper 1 it is -100.
- Sheets (Surfaces): **Copies** is 100 by default, and there is no **Rows** input.
- The order of some inputs differs. In OpenNest2 and OpenNestCollision, **Iterations** comes before **Options**; in OpenNestConstructive, **Seconds** does.
- Region Slits has no Topology output.
- Transform Object adds a moved copy once each time **Run** turns true. One Undo takes it back.

## Open Grasshopper 1 files { .fold }

Grasshopper 2 can open `.gh` and `.ghx` files. The OpenNest components are replaced by their Grasshopper 2 versions, and the
wires stay connected. Check these points afterwards:

- Options that were set on the component are not taken over. Set them again in the input panel.
- The **Rows** wire of Sheets (Surfaces) is lost.
- Components that Grasshopper 2 does not have (see above) are not replaced.

<div class="files" markdown>

<b>All examples</b> [Grasshopper 2](files/opennestexamplesgh2.zip)

</div>

# Parts longer than the sheet

A part can be longer than the sheet and still fit, if it lies at an angle. To let the solver find that angle, **do not limit
the rotation of the part**:

| | Grasshopper 1 | Grasshopper 2 |
| --- | --- | --- |
| **Rotations** on Geometry | leave it empty (or 0) | 0, the default |

A number in **Rotations** is a **limit**, not a hint: 4 allows only 0, 90, 180 and 270 degrees, and 1 keeps the part as
drawn. The part then stays outside the sheet, with **Sheet Id** `-1`.

[OpenNestConstructive](opennest_constructive.md) works the same way if its option **Extra Angles** is on and **Rotations** is not 1.

OpenNest1 has no limit per part. In Grasshopper 2 it simplifies the outlines, so use OpenNest2 there.

!!! note "Since release 2.97"
    Release 2.96 and older may leave such a part out even without a limit. Update OpenNest.
    A limit can work too when one of its angles fits: 12 allows 30 degrees. Release 2.97 still leaves some of these
    parts out, later releases place them.

## Example: 1250 x 100 on a 1200 x 800 sheet

**Files to download:**

- [⬇ long_part.ghx](files/geometry/long_part.ghx) (Grasshopper 1)
- [⬇ long_part.ghz](files/examples_gh2/geometry/long_part.ghz) (Grasshopper 2)

The part is 50 longer than the sheet. It fits only when it is turned by about 22 to 35 degrees. Set the **Run** toggles to
true and compare the two OpenNest2 components.

<figure class="shot" markdown>
[![Rhino with a long part lying diagonally on a sheet, and the definition in Grasshopper 1](img/long_parts/workspace.webp)](img/long_parts/workspace.webp){ target=_blank }
<figcaption markdown>The whole workspace: the long part lies at 28 degrees on the sheet. Click a picture to see it in full size.</figcaption>
</figure>

=== "Grasshopper 1"

    <figure class="shot" markdown>
    [![Grasshopper 1 definition with two OpenNest2 components and one OpenNest1 component](img/long_parts/long_part_canvas.webp)](img/long_parts/long_part_canvas.webp){ target=_blank }
    <figcaption markdown>Top: nothing is connected to **Rotations**, and the part fits. Middle: **Rotations** is 4, the solver turns orange and warns that the part was left out. Bottom: OpenNest1 has no limit per part and finds the angle by itself.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![A long blue part lying diagonally on a sheet](img/long_parts/long_part_rhino.webp)](img/long_parts/long_part_rhino.webp){ target=_blank }
    <figcaption markdown>**Rotations** empty: the part fits, turned by 28 degrees.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![An empty sheet with a long red part below it](img/long_parts/long_part_limit_rhino.webp)](img/long_parts/long_part_limit_rhino.webp){ target=_blank }
    <figcaption markdown>**Rotations** 4: the part (red) stays where it was drawn, outside the sheet.</figcaption>
    </figure>

=== "Grasshopper 2"

    <figure class="shot" markdown>
    [![Grasshopper 2 definition with two OpenNest2 components](img/long_parts/gh2_long_part_canvas.webp)](img/long_parts/gh2_long_part_canvas.webp){ target=_blank }
    <figcaption markdown>Top: **Rotations** is 0, and the part fits. Bottom: **Rotations** is 4, and OpenNest2 warns that the part was left out.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![A long blue part lying diagonally on a sheet](img/long_parts/gh2_long_part_rhino.webp)](img/long_parts/gh2_long_part_rhino.webp){ target=_blank }
    <figcaption markdown>**Rotations** 0: the part fits, turned by 28 degrees.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![An empty sheet with a long red part below it](img/long_parts/gh2_long_part_limit_rhino.webp)](img/long_parts/gh2_long_part_limit_rhino.webp){ target=_blank }
    <figcaption markdown>**Rotations** 4: the part (red) stays where it was drawn, outside the sheet.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![Rhino with a long part lying diagonally on a sheet, and the definition in Grasshopper 2](img/long_parts/gh2_workspace.webp)](img/long_parts/gh2_workspace.webp){ target=_blank }
    <figcaption markdown>The whole workspace with Grasshopper 2.</figcaption>
    </figure>

## It still stays outside

- Is there room at all? At every angle, the part must fit in both directions. A 1250 x 100 part does not fit on a
  1200 x 600 sheet.
- **Offset** on Geometry and on Sheets makes the part larger and the sheet smaller. Lower it to test.
- The option **Rotations** of OpenNest2 is not a limit. You can leave it as it is.
- Only this part should turn freely? Give the other parts a number and this part 0: **Rotations** takes one value per part.
  See [Rotation limits per group](geometry_srf.md#rotation-limits-per-group).

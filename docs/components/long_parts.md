# Parts longer than the sheet

A long part can fit at an angle. Leave **Rotations** on Geometry empty (Grasshopper 1) or 0 (Grasshopper 2): any number is a limit.

--8<-- "player_long_part.html"

## It still stays outside

- At its angle the part must fit in both directions: 1250 x 100 fits on 1200 x 800, not on 1200 x 600.
- **Offset** makes parts larger and sheets smaller. Lower it to test.
- Other parts need a limit? Give each part [its own value](geometry_srf.md#rotation-limits-per-group).
- [OpenNestConstructive](opennest_constructive.md) needs its option **Extra Angles**, and **Rotations** not 1.
- OpenNest1 in Grasshopper 2 simplifies outlines: use OpenNest2 there.
- Release 2.96 and older may leave the part out. Update OpenNest.

## Example file

- [⬇ long_part.ghx](files/geometry/long_part.ghx) (Grasshopper 1)
- [⬇ long_part.ghz](files/examples_gh2/geometry/long_part.ghz) (Grasshopper 2)

??? note "Pictures from Rhino"

    <figure class="shot" markdown>
    [![Rhino with a long part lying diagonally on a sheet, and the definition in Grasshopper 1](img/long_parts/workspace.webp)](img/long_parts/workspace.webp){ target=_blank }
    <figcaption markdown>The whole workspace: the long part lies at 28 degrees on the sheet.</figcaption>
    </figure>

    === "Grasshopper 1"

        <figure class="shot" markdown>
        [![Grasshopper 1 definition with two OpenNest2 components and one OpenNest1 component](img/long_parts/long_part_canvas.webp)](img/long_parts/long_part_canvas.webp){ target=_blank }
        <figcaption markdown>Top: nothing is connected to **Rotations**, and the part fits. Middle: **Rotations** is 4, the solver turns orange and warns that the part was left out. Bottom: OpenNest1 has no limit per part and finds the angle by itself.</figcaption>
        </figure>

        <figure class="shot" markdown>
        [![A long part lying diagonally on a sheet](img/long_parts/long_part_rhino.webp)](img/long_parts/long_part_rhino.webp){ target=_blank }
        <figcaption markdown>**Rotations** empty: the part fits, turned by 28 degrees.</figcaption>
        </figure>

        <figure class="shot" markdown>
        [![An empty sheet with a long part below it](img/long_parts/long_part_limit_rhino.webp)](img/long_parts/long_part_limit_rhino.webp){ target=_blank }
        <figcaption markdown>**Rotations** 4: the part stays where it was drawn, below the empty sheet.</figcaption>
        </figure>

    === "Grasshopper 2"

        <figure class="shot" markdown>
        [![Grasshopper 2 definition with two OpenNest2 components](img/long_parts/gh2_long_part_canvas.webp)](img/long_parts/gh2_long_part_canvas.webp){ target=_blank }
        <figcaption markdown>Top: **Rotations** is 0, and the part fits. Bottom: **Rotations** is 4, and OpenNest2 warns that the part was left out.</figcaption>
        </figure>

        <figure class="shot" markdown>
        [![A long part lying diagonally on a sheet](img/long_parts/gh2_long_part_rhino.webp)](img/long_parts/gh2_long_part_rhino.webp){ target=_blank }
        <figcaption markdown>**Rotations** 0: the part fits, turned by 28 degrees.</figcaption>
        </figure>

        <figure class="shot" markdown>
        [![An empty sheet with a long part below it](img/long_parts/gh2_long_part_limit_rhino.webp)](img/long_parts/gh2_long_part_limit_rhino.webp){ target=_blank }
        <figcaption markdown>**Rotations** 4: the part stays where it was drawn, below the empty sheet.</figcaption>
        </figure>

        <figure class="shot" markdown>
        [![Rhino with a long part lying diagonally on a sheet, and the definition in Grasshopper 2](img/long_parts/gh2_workspace.webp)](img/long_parts/gh2_workspace.webp){ target=_blank }
        <figcaption markdown>The whole workspace with Grasshopper 2.</figcaption>
        </figure>

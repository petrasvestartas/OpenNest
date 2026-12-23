# Parts longer than the sheet

A long part can fit at an angle. Leave **Rotations** on Geometry empty (Grasshopper 1) or 0 (Grasshopper 2): any number is a limit.

--8<-- "player_long_part.html"

## It still stays outside { .fold }

- At its angle the part must fit in both directions: 1250 x 100 fits on 1200 x 800, not on 1200 x 600.
- **Offset** makes parts larger and sheets smaller. Lower it to test.
- Other parts need a limit? Give each part [its own value](geometry_srf.md#rotation-limits-per-group).
- [OpenNestConstructive](opennest_constructive.md) needs its option **Extra Angles**, and **Rotations** not 1.
- OpenNest1 in Grasshopper 2 simplifies outlines: use OpenNest2 there.
- Release 2.96 and older may leave the part out. Update OpenNest.

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/geometry/small_long_part.ghx){ title="small_long_part.ghx" } [Grasshopper 2](files/examples_gh2/geometry/small_long_part.ghz){ title="small_long_part.ghz" }

<b>Larger example</b> [Grasshopper 1](files/geometry/long_part.ghx){ title="long_part.ghx" } [Grasshopper 2](files/examples_gh2/geometry/long_part.ghz){ title="long_part.ghz" }

</div>

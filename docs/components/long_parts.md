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

## Example files

- [⬇ small_long_part.ghx](files/geometry/small_long_part.ghx) (Grasshopper 1), the example above
- [⬇ small_long_part.ghz](files/examples_gh2/geometry/small_long_part.ghz) (Grasshopper 2), the example above
- [⬇ long_part.ghx](files/geometry/long_part.ghx) (Grasshopper 1), the whole example
- [⬇ long_part.ghz](files/examples_gh2/geometry/long_part.ghz) (Grasshopper 2), the whole example

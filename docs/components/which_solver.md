# Which solver?

OpenNest has three solvers for flat parts. They take the same [Sheets](sheets.md) and [Geometry](geometry.md) and give the
same outputs, so you can swap one for another and compare. The [Rhino command](../rhino/index.md) has all three under
**Engine**.

| | [OpenNest2](opennest2.md) | [OpenNestCollision](opennest_collision.md) | [OpenNestConstructive](opennest_constructive.md) |
| --- | --- | --- | --- |
| **Engine** in the Rhino command | NFP | Collision | Constructive |
| How it works | Slides parts along each other's outline and breeds better orders | Lets parts overlap, then pushes them apart | Places one part after another, then moves, swaps and re-inserts parts |
| Sheets | Any shape, any mix | Any shape, any mix | All the same upright rectangle, with the same holes |
| Angles | Even steps, plus angles that line up edges | Any angle | Even steps, plus angles that line up edges |
| Turning parts over | no | no | Option **Mirror** |
| Input order | Option **Input Order** | no | no |
| You limit it by | Iterations (generations) | Iterations (rounds) | Seconds |
| Same seed, same layout | yes | yes | not always: the time decides how far it gets |

## Where to start

- **OpenNest2** for most jobs. It is the only one with a fixed input order, and it has a fast packer for rectangles.
- **OpenNestCollision** when material is expensive and parts may turn to any angle. It packs long strips tightest.
- **OpenNestConstructive** for several equal rectangular sheets, when you want to say how long it may take, or when parts may be
  turned over.

For parts that touch and are cut with [Cut Lines](cut_lines.md#which-solver), start with OpenNest2 and compare OpenNestConstructive.
OpenNestCollision leaves small gaps, so it saves less.

No solver wins every job. If the sheet count matters, run two of them.

## Numbers

Twelve public test jobs from research on strip packing (clothes, a ship's parts, abstract shapes): all parts on one strip, as
short as possible, 60 seconds each. Density is the part of the used strip that is covered.

| Solver | Mean density |
| --- | --- |
| Collision | 82.2 % |
| Constructive, with layout search | 79.4 % |
| Constructive, without layout search | 72.7 % |

So on strips the collision solver is still ahead.

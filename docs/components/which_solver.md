# Which solver?

Start with OpenNest2. If a sheet matters, run a second one: the differences are small, and no solver wins every job.

| | |
| --- | --- |
| [OpenNest2](opennest2.md) | Most jobs, rectangles, a [given order](fixed_order.md) |
| [OpenNestCollision](opennest_collision.md) | Curved parts at any angle, one long strip |
| [OpenNestConstructive](opennest_constructive.md) | Many equal rectangular sheets, a time limit |
| [OpenNest1](opennest1.md) | Quick tests with few settings |
| [OpenNest3D](opennest3d.md) | Meshes in a box |

--8<-- "solver_live_race.html"

## Compare them { .fold }

| | [OpenNest2](opennest2.md) | [OpenNestCollision](opennest_collision.md) | [OpenNestConstructive](opennest_constructive.md) |
| --- | --- | --- | --- |
| **Engine** in the Rhino command | NFP | Collision | Constructive |
| How it works | Places part by part, tries many orders | Lets parts overlap, pushes them apart | Places part by part, then moves and swaps parts |
| Sheets | Any shape, any mix | Any shape, any mix | Any shape; equal ones are searched together, different ones in turn |
| Angles | Even steps, and lined up edges | Any | Even steps, and lined up edges |
| Touching parts, for [Cut Lines](cut_lines.md#which-solver) | Exactly | Small gaps stay | Exactly |
| [Fixed order](fixed_order.md) | Option **Input Order** | no | Option **Input Order** |
| Turning parts over | no | no | Option **Mirror** |
| You limit it by | **Iterations** | **Iterations** | **Seconds** |
| Same seed, same layout | yes | with the same number of processor cores | not always |
| Sheets used, mean of six jobs | 1.79 | 1.80 | 1.76 |
| Processor time, mean of six jobs | 1 s | 15 s | 20 s |

## How it was measured { .fold }

Six made-up jobs, gap 4, sheets 300 x 200, default settings, mean of five seeds, version 2.104. The last sheet counts by the part of
it that is used. Bold: least material.

| Job | Parts | OpenNest2 | OpenNest2, 40 iterations | OpenNestCollision | OpenNestConstructive |
| --- | --- | --- | --- | --- | --- |
| Mixed | 32 | 1.90 | **1.89** | 1.92 | 1.98 |
| Rectangles | 38 | 1.94 | 1.94 | 1.96 | **1.91** |
| Curved | 31 | 1.63 | 1.59 | 1.60 | **1.58** |
| Notched | 27 | 2.13 | 2.10 | 2.11 | **2.08** |
| Triangles | 32 | 1.79 | 1.78 | **1.62** | 1.68 |
| Frames | 30 | **1.35** | **1.35** | 1.61 | **1.35** |
| **Mean** | | 1.79 | 1.78 | 1.80 | 1.76 |

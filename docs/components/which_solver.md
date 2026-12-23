# Which solver?

--8<-- "solver_live_race.html"

- **Most jobs, rectangles, a [fixed order](fixed_order.md):** OpenNest2.
- **Curved parts at any angle, one long strip:** OpenNestCollision.
- **Many equal rectangular sheets, or a time limit:** OpenNestConstructive.

If a sheet matters, run two of them.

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
| Sheets used, mean of six jobs | 1.83 | 1.80 | 1.76 |
| Processor time, mean of six jobs | 2 s | 15 s | 20 s |
| Long strips, share covered | not measured | 82.2 % | 79.4 % |

??? note "How it was measured"
    Six made-up jobs, gap 4, sheets 300 x 200, default settings, mean of five seeds, two processor cores. All parts were placed and every
    layout was checked. The last sheet counts by the part of it that is used. Bold: least material. No solver wins every job.

    | Job | Parts | OpenNest2 | OpenNest2, 40 iterations | OpenNestCollision | OpenNestConstructive |
    | --- | --- | --- | --- | --- | --- |
    | Mixed | 32 | 1.92 | **1.90** | 1.92 | 1.97 |
    | Rectangles | 38 | 1.95 | 1.95 | 1.96 | **1.91** |
    | Curved | 31 | 1.64 | 1.62 | 1.60 | **1.58** |
    | Notched | 27 | 2.30 | 2.19 | 2.11 | **2.10** |
    | Triangles | 32 | 1.84 | 1.81 | **1.62** | 1.68 |
    | Frames | 30 | **1.35** | **1.35** | 1.61 | **1.35** |
    | **Mean** | | 1.83 | 1.80 | 1.80 | 1.76 |

    Long strips: twelve public jobs from research on strip packing, 60 seconds each. Without **Layout Search**, OpenNestConstructive
    covers 72.7 %.

[OpenNest1](opennest1.md) is OpenNest2 with fewer settings. For meshes in a box see [OpenNest3D](opennest3d.md).

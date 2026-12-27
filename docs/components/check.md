# Check

Before you cut: what would go wrong, in plain words and with the place.

<figure class="shot" markdown>
[![Drawing: a nest with five faults, marked in pink: parts too close for the tool, a slot narrower than the tool, a part over the sheet edge, a part against the grain and an engraving outside its part](img/check/check.webp)](img/check/check.webp){ target=_blank }
<figcaption>Drawing</figcaption>
</figure>

[Example in C++, C#](../api/cpp/18_fabrication.md) and [Python](https://petrasvestartas.github.io/compas_nest/examples/26_fabrication/).

**No findings do not mean that all is fine.** The report says what was looked at and what was not. It is geometry only: look at the paths in your CAM program and make a test cut first.

**Tested in a cutting simulation, not on a machine.** Slanted edges with the plates of a timber arch and a folding, and with random parts.

## What it finds

| Kind | Level | Meaning |
| --- | --- | --- |
| **Near** | 1 | Two parts overlap, or the gap is narrower than the **Kerf**. |
| **Slant** | 1 | A leaning tool reaches further than its width: a part with slanted edges needs more room than the gap. |
| **Reach** | 1 | The tool does not fit into a slot, a notch or a hole. |
| **Corner** | 2 | A round tool leaves material in a sharp inside corner. Where an edge runs to a point, a smaller tool does not help: it needs another cut. |
| **Sheet** | 1 | A part lies over the edge or over a hole of the sheet. |
| **Grain** | 1 | A part does not lie along the grain of the sheet. |
| **Twice** | 1 or 2 | The lines have the kerf in them twice, or not at all. |
| **Mark** | 1 | An engraving runs outside its part. |
| **LeftOut** | 1 | Copies that are on no sheet. |

Level 1 has to be changed, level 2 is to be looked at.

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Geometry** | Generic | tree | The parts you give to the solver: the output of [Geometry](geometry.md). Curves on them count as engravings. |
| **Transforms** | Transform | tree | The Transforms output of the solver. |
| **Sheets** | Curve | tree | The Sheets output of the solver. |
| **Kerf** | Number | item | Full width of the cut, the same as in the solver: of the laser, the saw or the tool. 0 = not known, then nothing about the tool is checked. _Default: 0._ |
| **Cut Lines** | Curve | tree | The lines you cut, to see whether the kerf is in them twice. Empty = not checked. |
| **Thickness** | Number | item | Only for slanted edges, together with **Above**: the thickness, in model units. _Default: 0._ |
| **Above** | Curve | tree | Only for slanted edges: the outline and the holes of the upper side, one branch per part, with the same points in the same order as in **Geometry**, which is then the lower side. Empty = upright edges. |
| **Sheet Grain** | Number | list | **Sheet Grain** of [Sheets](sheets.md), one value or one per sheet. Only counts for parts with a grain. _Default: 0._ |
| **Names** | Text | list | One text per part, in the order of your outlines; a shorter list repeats. Empty = numbers from 0. |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Report** | Text | All findings, then where nothing was found and what was not checked, for a panel. |
| **Findings** | Text | One text per finding: first what has to be changed, then what to look at. |
| **Points** | Point | Where it is on the sheet, one per finding. |
| **Parts** | Integer | Number of the part, from 0, one per finding. -1 = no single part. |
| **Kinds** | Text | The kind, one per finding. |
| **Levels** | Integer | 1 = has to be changed, 2 = to look at, one per finding. |

The [Rhino command](../rhino/index.md) runs the same check after every nest. In code: [`on_check_run`](../api/reference.md#nfp_nest), `Check` of a `NestingResult` in C#, `check` in C++, `check_cuts` in compas_nest, `before_cutting` in the [MCP server](../mcp.md).

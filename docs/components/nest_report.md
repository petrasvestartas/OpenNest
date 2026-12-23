# Nest Report

How full the sheets are, where every part lies, what is left out, and how much there is to cut: as text and as CSV.

--8<-- "player_nest_report.html"

For a file, give **File** a path and connect a Button to **Write**.

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Geometry** | Generic | tree | The parts you give to the solver: the output of [Geometry](geometry.md). For [OpenNest1](opennest1.md) the same curves or surfaces as in its Geo input. |
| **Transforms** | Transform | tree | The Transforms output of the solver. |
| **Sheets** | Curve | tree | The Sheets output of the solver. |
| **Cut Lines** | Curve | tree | The Lines output of [Cut Lines](cut_lines.md), or any curves you cut, to count their length and starts. Empty = the outlines and holes of the parts, one start each. |
| **Names** | Text | list | One text per part, in the order of your outlines; a shorter list repeats. In a flat list of outlines, holes do not count. Empty = numbers from 0. |
| **File** | Text | item | Where to write the CSV. An existing file is replaced. Empty = no file. |
| **Write** | Boolean | item | Write the file: connect a Button. _Default: False._ |
| **Smallest Rest** | Number | item | A narrower rest is waste. In model units, 0 = a tenth of the short side of the sheet. _Default: 0._ |
| **Rest Gap** | Number | item | Distance from the last part to the cut, in model units. _Default: 0._ |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Report** | Text | The report for a panel, lengths in model units. Sheets count from 0. |
| **CSV** | Text | The same for a spreadsheet: a table of the sheets, an empty line, a table of the parts. |
| **Used** | Number | How full every sheet is, in percent of its area. |
| **Free** | Curve | The largest empty rectangle of every sheet, parallel to the axes. With slanted edges around it, close to the largest. |
| **Rest** | Curve | What is left of every sheet behind one straight cut, for the next job. See [Offcuts first](offcuts.md). |

## Example

- [⬇ small_nest_report.ghx](files/nest_report/small_nest_report.ghx) (Grasshopper 1), the example above
- [⬇ small_nest_report.ghz](files/examples_gh2/nest_report/small_nest_report.ghz) (Grasshopper 2), the example above
- The whole example with eight parts: [⬇ nest_report.ghx](files/nest_report/nest_report.ghx), [⬇ nest_report.ghz](files/examples_gh2/nest_report/nest_report.ghz)

=== "Grasshopper 1"

    <figure class="shot" markdown>
    [![Grasshopper 1 definition: Sheets and Geometry, OpenNest2, Nest Report and a panel with the report](img/nest_report/report_canvas.webp)](img/nest_report/report_canvas.webp){ target=_blank }
    <figcaption markdown>**Transforms** and **Sheets** go from the solver to Nest Report.</figcaption>
    </figure>

=== "Grasshopper 2"

    <figure class="shot" markdown>
    [![The same definition in Grasshopper 2](img/nest_report/gh2_report_canvas.webp)](img/nest_report/gh2_report_canvas.webp){ target=_blank }
    <figcaption markdown>Grasshopper 2.</figcaption>
    </figure>

<figure class="shot" markdown>
[![Two sheets of black parts, the largest empty rectangle of each in pink](img/nest_report/report_rhino.webp)](img/nest_report/report_rhino.webp){ target=_blank }
<figcaption markdown>**Free** in Rhino: the largest empty rectangle of every sheet, pink.</figcaption>
</figure>

The [Rhino command](../rhino/index.md) prints a short report when it is done.

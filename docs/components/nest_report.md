# Nest Report

How full the sheets are, where every part lies, what is left out, and how much there is to cut.

--8<-- "player_nest_report.html"

=== "Grasshopper 1"

    <figure class="shot pair" markdown>
    [![Screenshot of Grasshopper 1: definition with Nest Report](img/nest_report/capture_gh1_canvas.webp)](img/nest_report/capture_gh1_canvas.webp){ target=_blank }
    [![Screenshot of Rhino: the result, baked as black hatches](img/nest_report/capture_gh1_rhino.webp)](img/nest_report/capture_gh1_rhino.webp){ target=_blank }
    </figure>

=== "Grasshopper 2"

    <figure class="shot pair" markdown>
    [![Screenshot of Grasshopper 2: definition with Nest Report](img/nest_report/capture_gh2_canvas.webp)](img/nest_report/capture_gh2_canvas.webp){ target=_blank }
    [![Screenshot of Rhino: the result, baked as black hatches](img/nest_report/capture_gh2_rhino.webp)](img/nest_report/capture_gh2_rhino.webp){ target=_blank }
    </figure>

For a file, give **File** a path and connect a Button to **Write**. The [Rhino command](../rhino/index.md) prints a short report when it is done.

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Geometry** | Generic | tree | The parts you give to the solver: the output of [Geometry](geometry.md). For [OpenNest1](opennest1.md) the same curves or surfaces as in its Geo input. |
| **Transforms** | Transform | tree | The Transforms output of the solver. |
| **Sheets** | Curve | tree | The Sheets output of the solver. |
| **Cut Lines** | Curve | tree | The Lines output of [Cut Lines](cut_lines.md), or any curves you cut, to count their length and starts; with a **Kerf** there, those of the tool path. Empty = the outlines and holes of the parts, one start each. |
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

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/nest_report/small_nest_report.ghx){ title="small_nest_report.ghx" } [Grasshopper 2](files/examples_gh2/nest_report/small_nest_report.ghz){ title="small_nest_report.ghz" }

<b>Larger example</b> [Grasshopper 1](files/nest_report/nest_report.ghx){ title="nest_report.ghx" } [Grasshopper 2](files/examples_gh2/nest_report/nest_report.ghz){ title="nest_report.ghz" }

</div>

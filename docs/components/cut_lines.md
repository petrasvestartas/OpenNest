# Cut Lines

Cuts a line that two parts share only once. Nest with **Offset** 0.

--8<-- "player_cut_lines.html"

=== "Grasshopper 1"

    <figure class="shot pair" markdown>
    [![Screenshot of Grasshopper 1: definition with Cut Lines](img/cut_lines/capture_gh1_canvas.webp)](img/cut_lines/capture_gh1_canvas.webp){ target=_blank }
    [![Screenshot of Rhino: the result, baked as black hatches](img/cut_lines/capture_gh1_rhino.webp)](img/cut_lines/capture_gh1_rhino.webp){ target=_blank }
    </figure>

=== "Grasshopper 2"

    <figure class="shot pair" markdown>
    [![Screenshot of Grasshopper 2: definition with Cut Lines](img/cut_lines/capture_gh2_canvas.webp)](img/cut_lines/capture_gh2_canvas.webp){ target=_blank }
    [![Screenshot of Rhino: the result, baked as black hatches](img/cut_lines/capture_gh2_rhino.webp)](img/cut_lines/capture_gh2_rhino.webp){ target=_blank }
    </figure>

**Not for exact sizes:** both parts lose half a kerf on a shared line. **Parts can move** after the first cut: use tabs or a vacuum table.

## Inputs { .fold }

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Borders** | Curve | tree | Outlines of the placed parts: **Borders** of a solver, or any curves in the XY plane. |
| **Tolerance** | Number | item | Lines closer than this count as one (model units). 0 = automatic, enough for OpenNest2 and OpenNestConstructive. OpenNestCollision: try 0.5 mm. _Default: 0._ |
| **Sheets** | Curve | tree | **Sheets** of the solver: lines on the sheet edge are left out, one branch per sheet. Empty = cut every part all around. |

## Outputs { .fold }

| Parameter | Type | Description |
| --- | --- | --- |
| **Lines** | Curve | Cutting lines in cutting order with short moves in between, joined to long polylines. Inner cuts come before the border. |
| **Length** | Number | Total length to cut |
| **Saved** | Text | Length saved, and starts before and after |
| **Starts** | Integer | How often the laser starts |
| **Shared** | Curve | The shared lines, for display. They are already in Lines. |

## Which solver { .fold }

OpenNest2 or OpenNestConstructive: their parts touch exactly. Length saved, mean of ten seeds, smallest and largest in brackets:

| Parts | OpenNest2 | OpenNestConstructive | OpenNestCollision |
| --- | --- | --- | --- |
| Rectangles | 50.1 % (50.1 to 50.1) | 52.8 % (51.5 to 53.9) | 43.4 % (35.5 to 47.2) |
| Notched | 36.0 % (35.0 to 36.9) | 34.2 % (32.6 to 36.2) | 18.7 % (14.6 to 28.6) |
| Frames | 32.4 % (32.1 to 32.4) | 30.7 % (28.2 to 31.6) | 16.9 % (9.6 to 27.5) |
| Mixed | 31.2 % (29.4 to 32.6) | 26.8 % (24.3 to 29.6) | 13.1 % (2.3 to 19.8) |
| Triangles | 31.0 % (25.0 to 39.3) | 30.0 % (26.0 to 34.0) | 12.1 % (5.5 to 20.5) |
| Curved | 0.5 % (0.3 to 0.8) | 0.5 % (0.2 to 0.8) | 0.1 % (0.0 to 0.2) |

Gap 0, lines on the sheet edge left out. Curved parts share almost nothing. For the jobs see [Which solver?](which_solver.md)

In code: [`on_cut_lines`](../api/reference.md#nfp_nest), with examples in [C++](../api/cpp/13_cut_lines.md) and [C#](../api/csharp/13_cut_lines.md).

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/cut_lines/small_cut_lines.ghx){ title="small_cut_lines.ghx" } [Grasshopper 2](files/examples_gh2/cut_lines/small_cut_lines.ghz){ title="small_cut_lines.ghz" }

<b>Larger example</b> [Grasshopper 1](files/cut_lines/cut_lines.ghx){ title="cut_lines.ghx" } [Grasshopper 2](files/examples_gh2/cut_lines/cut_lines.ghz){ title="cut_lines.ghz" }

</div>

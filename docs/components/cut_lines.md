# Cut Lines

Cuts a line that two parts share only once. Nest with **Offset** 0, then wire **Borders** and **Sheets** of the solver into it.

--8<-- "player_cut_lines.html"

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Borders** | Curve | tree | Outlines of the placed parts: **Borders** of a solver, or any curves in the XY plane. |
| **Tolerance** | Number | item | Lines closer than this count as one (model units). 0 = automatic, enough for OpenNest2 and OpenNestConstructive. OpenNestCollision: try 0.5 mm. _Default: 0._ |
| **Sheets** | Curve | tree | **Sheets** of the solver: lines on the sheet edge are left out, one branch per sheet. Empty = cut every part all around. |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Lines** | Curve | Cutting lines in cutting order with short moves in between, joined to long polylines. Inner cuts come before the border. |
| **Length** | Number | Total length to cut |
| **Saved** | Text | Length saved, and starts before and after |
| **Starts** | Integer | How often the laser starts |
| **Shared** | Curve | The shared lines, for display. They are already in Lines. |

!!! warning "When not to use it"
    - **The kerf matters.** Both parts lose half a kerf on a shared line, and the machine cannot correct it. For exact sizes keep a [gap](sheets_and_clearance.md#clearance).
    - **Parts can move** after the first cut, and the neighbour is then cut wrong. Use tabs or a vacuum table.

## Which solver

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

## Example file

- [⬇ small_cut_lines.ghx](files/cut_lines/small_cut_lines.ghx) (Grasshopper 1), the example above
- [⬇ small_cut_lines.ghz](files/examples_gh2/cut_lines/small_cut_lines.ghz) (Grasshopper 2), the example above
- [⬇ cut_lines.ghx](files/cut_lines/cut_lines.ghx) (Grasshopper 1), the whole example
- [⬇ cut_lines.ghz](files/examples_gh2/cut_lines/cut_lines.ghz) (Grasshopper 2), the whole example

In code: [`on_cut_lines`](../api/reference.md#nfp_nest), with examples in [C++](../api/cpp/13_cut_lines.md) and [C#](../api/csharp/13_cut_lines.md).

??? note "Pictures from Rhino"

    <figure class="shot" markdown>
    [![24 rectangles, triangles and trapezoids that touch, with orange shared lines](img/cut_lines/cut_lines_rhino.webp)](img/cut_lines/cut_lines_rhino.webp){ target=_blank }
    <figcaption markdown>Orange: lines that two parts share. Without Cut Lines the laser cuts them twice.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![The same sheet with only the cutting lines, in orange](img/cut_lines/cut_lines_result_rhino.webp)](img/cut_lines/cut_lines_result_rhino.webp){ target=_blank }
    <figcaption markdown>The result, **Lines**: every line once, joined to 15 polylines instead of 24 outlines, and no cut on the edge of the sheet.</figcaption>
    </figure>

    === "Grasshopper 1"

        <figure class="shot" markdown>
        [![Grasshopper 1 definition: Sheets and Geometry, OpenNest2, Cut Lines and a panel with the length saved](img/cut_lines/cut_lines_canvas.webp)](img/cut_lines/cut_lines_canvas.webp){ target=_blank }
        <figcaption markdown>Grasshopper 1. **Borders** and **Sheets** of the solver go into Cut Lines.</figcaption>
        </figure>

    === "Grasshopper 2"

        <figure class="shot" markdown>
        [![The same definition in Grasshopper 2](img/cut_lines/gh2_cut_lines_canvas.webp)](img/cut_lines/gh2_cut_lines_canvas.webp){ target=_blank }
        <figcaption markdown>Grasshopper 2.</figcaption>
        </figure>

        <figure class="shot" markdown>
        [![The same parts nested in Grasshopper 2 with orange shared lines](img/cut_lines/gh2_cut_lines_rhino.webp)](img/cut_lines/gh2_cut_lines_rhino.webp){ target=_blank }
        <figcaption markdown>The same result in Grasshopper 2.</figcaption>
        </figure>

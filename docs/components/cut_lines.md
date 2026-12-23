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

Start with OpenNest2, **Rotations** 4 for right angles. Length saved, mean of ten seeds:

| Parts | OpenNest2 | OpenNestConstructive | OpenNestCollision |
| --- | --- | --- | --- |
| Rectangles | 38.6 % | 35.8 % | 18.3 % |
| Trapezoids | 31.4 % | 32.3 % | 8.0 % |
| Mixed parts | 27.8 % | 25.4 % | 1.2 % |
| Triangles | 25.2 % | 22.2 % | 0 % |
| Curved parts | 9.0 % | 9.4 % | 1.3 % |

??? note "All measurements and limits"

    Parts that touch on sheets of 1200 x 800 mm, lines on the sheet edge **not** left out. OpenNest2: 4 rotations, Gravity, 12 iterations. OpenNestConstructive: 10 seconds.

    Smallest and largest saving of ten seeds:

    | Parts | OpenNest2 | OpenNestConstructive | OpenNestCollision | OpenNestCollision, Tolerance 0.5 mm |
    | --- | --- | --- | --- | --- |
    | Rectangles | 38.6 % (38.6 to 38.6) | 35.8 % (34.6 to 37.3) | 18.3 % (5.1 to 29.0) | 21.7 % (14.2 to 29.0) |
    | Trapezoids | 31.4 % (31.4 to 31.4) | 32.3 % (27.1 to 38.2) | 8.0 % (0 to 20.7) | 16.9 % (5.5 to 27.1) |
    | Mixed parts | 27.8 % (26.1 to 28.2) | 25.4 % (22.4 to 28.6) | 1.2 % (0 to 2.3) | 5.9 % (2.3 to 10.5) |
    | Triangles | 25.2 % (24.5 to 27.9) | 22.2 % (22.1 to 22.4) | 0 % | 2.0 % (0 to 4.4) |
    | Curved parts | 9.0 % (8.2 to 9.7) | 9.4 % (7.6 to 12.0) | 1.3 % (0.2 to 3.0) | 4.3 % (2.8 to 6.0) |

    Starts, mean of the same runs:

    | Parts | Before | OpenNest2 | OpenNestConstructive |
    | --- | --- | --- | --- |
    | Rectangles | 40 | 19.0 | 31.8 |
    | Trapezoids | 26 | 14.0 | 21.5 |
    | Mixed parts | 40 | 31.3 | 34.2 |
    | Triangles | 36 | 10.4 | 11.0 |
    | Curved parts | 30 | 27.8 | 24.3 |

    - A shared line saves at most half of the length. Time also depends on starts and empty moves.
    - More rotations are not better: with 8, trapezoids fell from 31.4 % to 24.7 %.
    - **Packing** Squeeze saved more on triangles (36.0 %) and mixed parts (30.9 %), Box on trapezoids (34.7 %). One seed each.
    - Curves share a line only where both have the same whole arc.
    - Three or more nearly parallel lines with gaps close to Tolerance are not always joined.
    - Overlapping parts are not repaired.

## Example file

- [⬇ small_cut_lines.ghx](files/cut_lines/small_cut_lines.ghx) (Grasshopper 1), the example above
- [⬇ small_cut_lines.ghz](files/examples_gh2/cut_lines/small_cut_lines.ghz) (Grasshopper 2), the example above
- [⬇ cut_lines.ghx](files/cut_lines/cut_lines.ghx) (Grasshopper 1), the whole example
- [⬇ cut_lines.ghz](files/examples_gh2/cut_lines/cut_lines.ghz) (Grasshopper 2), the whole example

In code: [`on_cut_lines`](../api/reference.md#nfp_nest), with examples in [C++](../api/cpp/13_cut_lines.md) and [C#](../api/csharp/13_cut_lines.md).

??? note "Pictures from Rhino"

    <figure class="shot" markdown>
    [![20 rectangles, triangles and trapezoids that touch, with orange shared lines](img/cut_lines/cut_lines_rhino.webp)](img/cut_lines/cut_lines_rhino.webp){ target=_blank }
    <figcaption markdown>Orange: lines that two parts share. Without Cut Lines the laser cuts them twice.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![24 rectangles, triangles and trapezoids that touch, with orange shared lines](img/cut_lines/cut_lines_straight_rhino.webp)](img/cut_lines/cut_lines_straight_rhino.webp){ target=_blank }
    <figcaption markdown>Parts with long straight edges: 40.7 % less to cut. That includes the lines on the edge of the sheet.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![The same sheet with only the cutting lines, in orange](img/cut_lines/cut_lines_result_rhino.webp)](img/cut_lines/cut_lines_result_rhino.webp){ target=_blank }
    <figcaption markdown>The result, **Lines**: every line once, joined to 20 polylines instead of 24 outlines, and no cut on the edge of the sheet.</figcaption>
    </figure>

    === "Grasshopper 1"

        <figure class="shot" markdown>
        [![Grasshopper 1 definition: sheet and parts, OpenNest1, Cut Lines and a panel with the length saved](img/cut_lines/cut_lines_canvas.webp)](img/cut_lines/cut_lines_canvas.webp){ target=_blank }
        <figcaption markdown>Grasshopper 1. **Geo** and **Sheets** of the solver go into Cut Lines.</figcaption>
        </figure>

    === "Grasshopper 2"

        <figure class="shot" markdown>
        [![The same definition in Grasshopper 2](img/cut_lines/gh2_cut_lines_canvas.webp)](img/cut_lines/gh2_cut_lines_canvas.webp){ target=_blank }
        <figcaption markdown>Grasshopper 2.</figcaption>
        </figure>

        <figure class="shot" markdown>
        [![Mixed parts nested in Grasshopper 2 with orange shared lines](img/cut_lines/gh2_cut_lines_rhino.webp)](img/cut_lines/gh2_cut_lines_rhino.webp){ target=_blank }
        <figcaption markdown>The same parts in Grasshopper 2.</figcaption>
        </figure>

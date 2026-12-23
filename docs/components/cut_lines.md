# Cut Lines

Turns parts that touch into cutting lines in which every line that two parts share appears only once. A laser then
cuts less and starts less often.

## Example

**Files to download:**

- [⬇ cut_lines.ghx](files/cut_lines/cut_lines.ghx) (Grasshopper 1)
- [⬇ cut_lines.ghz](files/examples_gh2/cut_lines/cut_lines.ghz) (Grasshopper 2)

Set **Offset** on [Geometry](geometry.md) and on [Sheets](sheets.md) to 0, nest with [OpenNest2](opennest2.md), and wire
**Borders** and **Sheets** of the solver into Cut Lines. The file holds two nests: mixed parts, and parts with long
straight edges.

<figure class="shot" markdown>
[![Rhino with a nested sheet and orange shared lines on the left, the Cut Lines definition in Grasshopper 1 on the right](img/cut_lines/workspace.webp)](img/cut_lines/workspace.webp){ target=_blank }
<figcaption markdown>Mixed parts. Orange: lines that two parts share. Without Cut Lines the laser cuts them twice.</figcaption>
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
    [![Grasshopper 1 definition: Sheets and Geometry, OpenNest2, Cut Lines and a panel with the length saved](img/cut_lines/cut_lines_canvas.webp)](img/cut_lines/cut_lines_canvas.webp){ target=_blank }
    <figcaption markdown>Grasshopper 1. **Borders** and **Sheets** of the solver go into Cut Lines.</figcaption>
    </figure>

=== "Grasshopper 2"

    <figure class="shot" markdown>
    [![The same definition in Grasshopper 2](img/cut_lines/gh2_cut_lines_canvas.webp)](img/cut_lines/gh2_cut_lines_canvas.webp){ target=_blank }
    <figcaption markdown>Grasshopper 2.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![Mixed parts nested in Grasshopper 2 with orange shared lines](img/cut_lines/gh2_cut_lines_rhino.webp)](img/cut_lines/gh2_cut_lines_rhino.webp){ target=_blank }
    <figcaption markdown>The mixed parts in Grasshopper 2. A circle touches its neighbours only in a point, so it saves nothing.</figcaption>
    </figure>

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Borders** | Curve | tree | Outlines and holes of the placed parts: the Borders output of a solver, or any curves in the XY plane. |
| **Tolerance** | Number | item | Lines closer than this count as one line, in model units. No line moves further than this. 0 = automatic: 1/10000 of the middle part size, enough for OpenNest2 and OpenNestConstructive. OpenNestCollision leaves larger gaps: try 0.5 mm. _Default: 0._ |
| **Sheets** | Curve | tree | Optional: the Sheets output of the solver. Lines on the edge of a sheet or of its holes are left out, because they need no cut, and the result has one branch per sheet. Empty = every line is kept. |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Lines** | Curve | Cutting lines in cutting order: what lies inside a part before its border, then the nearest next start. One branch per sheet. A part that touches nothing comes back as the original curve. |
| **Length** | Number | Total length to cut. |
| **Saved** | Text | Length saved, in model units and percent, and the number of starts before and after. |
| **Starts** | Integer | How often the laser starts: the number of lines. |
| **Shared** | Curve | The lines that parts have in common, for display. They are already in Lines. |

The message below the component shows the tolerance that was used.

!!! warning "Sheets removes the cut along the sheet edge"
    Wire Sheets only if the edge of the sheet is a good edge for your parts. Leave it empty to cut every part all around.

## How much it saves

Measured with parts that touch, on sheets of 1200 x 800 mm, with OpenNest2 (4 rotations, Gravity, 12 iterations) and
automatic tolerance. Lines on the edge of the sheet are **not** left out here, so the saving comes from shared lines only.

| Parts | Length before | Length after | Saved | Starts before | Starts after |
| --- | --- | --- | --- | --- | --- |
| Rectangles | 27 600 mm | 16 950 mm | 38.6 % | 40 | 19 |
| Trapezoids | 17 607 mm | 12 079 mm | 31.4 % | 26 | 14 |
| Mixed parts | 26 116 mm | 18 751 mm | 28.2 % | 40 | 31 |
| Triangles | 23 078 mm | 16 638 mm | 27.9 % | 36 | 12 |
| Curved parts | 15 346 mm | 14 004 mm | 8.7 % | 30 | 27 |

A shared line can save at most half of the length. Less length does not mean the same saving in time: piercing and
travel count as well.

## Which solver

Length saved with Offset 0 on the same parts, mean of ten seeds, smallest and largest value in brackets:

| Parts | OpenNest2 | OpenNestConstructive | OpenNestCollision | OpenNestCollision, Tolerance 0.5 mm |
| --- | --- | --- | --- | --- |
| Rectangles | 38.6 % (38.6 to 38.6) | 35.8 % (34.6 to 37.3) | 18.3 % (5.1 to 29.0) | 21.7 % (14.2 to 29.0) |
| Trapezoids | 31.4 % (31.4 to 31.4) | 32.3 % (27.1 to 38.2) | 8.0 % (0 to 20.7) | 16.9 % (5.5 to 27.1) |
| Mixed parts | 27.8 % (26.1 to 28.2) | 25.4 % (22.4 to 28.6) | 1.2 % (0 to 2.3) | 5.9 % (2.3 to 10.5) |
| Triangles | 25.2 % (24.5 to 27.9) | 22.2 % (22.1 to 22.4) | 0 % | 2.0 % (0 to 4.4) |
| Curved parts | 9.0 % (8.2 to 9.7) | 9.4 % (7.6 to 12.0) | 1.3 % (0.2 to 3.0) | 4.3 % (2.8 to 6.0) |

Number of starts, mean of the same runs:

| Parts | Before | OpenNest2 | OpenNestConstructive |
| --- | --- | --- | --- |
| Rectangles | 40 | 19.0 | 31.8 |
| Trapezoids | 26 | 14.0 | 21.5 |
| Mixed parts | 40 | 31.3 | 34.2 |
| Triangles | 36 | 10.4 | 11.0 |
| Curved parts | 30 | 27.8 | 24.3 |

- **Start with OpenNest2.** It saves most on rectangles, mixed parts and triangles, starts less often on all parts with straight
  edges, and its result hardly depends on the seed. Its parts really touch: most gaps are exactly 0, and along slanted edges at
  most about 0.01 mm on parts of 300 mm.
- **Try OpenNestConstructive as well** (here with 10 seconds). Its parts touch too, so the automatic tolerance is enough. It is
  close behind, and a little ahead on trapezoids and curved parts. The result changes with the seed: on trapezoids from 27 % to
  38 %, so a few seeds can pay off.
- **OpenNestCollision** leaves gaps of 0.001 to more than 0.5 mm and saves the least.
- **Rotations** (OpenNest2): 4 is a good value for parts with right angles. With 8, trapezoids fell from 31.4 % to 24.7 % and mixed parts
  from 28.2 % to 22.7 %.
- **Packing** (OpenNest2): Squeeze saved more on triangles (36.0 %) and mixed parts (30.9 %), Box on trapezoids (34.7 %). Bottom Left saved
  the least. For rectangles all settings gave the same.

Rotations and Packing were compared with one seed. All numbers come from one set of parts, so try your own.

## When not to use it

- **The kerf matters.** The laser burns away a strip as wide as the kerf. On a shared line both parts lose half of it, and the
  usual kerf compensation of the machine cannot be used there, because there is a part on both sides. A part with shared
  lines on two opposite sides becomes one kerf too small. For exact sizes, keep a gap: see [Clearance](sheets_and_clearance.md#clearance).
- **Parts can move.** After the first cut a part may tip or shift, and its neighbour, which uses the same line, is then cut wrong. Use
  tabs, thin sheets that lie flat, or a vacuum table.
- **Curved parts** rarely share a line. Arcs match only if both parts have the same whole arc. A curve that touches another
  part comes back as a polyline, as fine as the tolerance of the document.
- Chains of three or more nearly parallel lines, with gaps close to Tolerance, are not always joined completely.
- Lines that cross are not split: Cut Lines does not repair overlapping parts.

## In code

The same function is in the C library: [`on_cut_lines`](../api/reference.md#nfp_nest), with an example in
[C++](../api/cpp/13_cut_lines.md) and [C#](../api/csharp/13_cut_lines.md).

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

<figure class="shot" markdown>
[![Drawing: without Kerf the cut takes half its width from both parts, with Kerf both keep their size](img/kerf_grain/cut_lines_kerf.webp)](img/kerf_grain/cut_lines_kerf.webp){ target=_blank }
<figcaption>Drawing</figcaption>
</figure>

**Exact sizes:** set the same **Kerf** here and in the solver. **The laser software must not compensate a second time:** set its kerf offset to 0, or the parts get too large.

**Parts can move** after the first cut: use tabs or a vacuum table.

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Borders** | Curve | tree | Outlines of the placed parts: **Borders** of a solver, or any curves in the XY plane. |
| **Tolerance** | Number | item | Lines closer than this count as one (model units). 0 = automatic, enough for OpenNest2 and OpenNestConstructive. OpenNestCollision: try 0.5 mm. _Default: 0._ |
| **Sheets** | Curve | tree | **Sheets** of the solver: one branch per sheet. Every part is cut all around, also on the sheet edge. |
| **Kerf** | Number | item | Full width of the cut (model units), not half of it. **Lines** becomes the tool path, half a Kerf outside the parts and inside their holes. _Default: 0, the outlines themselves._ |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Lines** | Curve | Cutting lines in cutting order with short moves in between, joined to long polylines. Inner cuts come before the border. |
| **Length** | Number | Total length to cut |
| **Saved** | Text | Length saved, and starts before and after |
| **Starts** | Integer | How often the laser starts |
| **Shared** | Curve | The shared lines, for display. They are already in Lines. |

## Good to know

- **Warning, parts are closer than the kerf:** set the same **Kerf** in the solver.
- Holes narrower than the Kerf are not cut. Inside corners keep a radius of half the Kerf.
- For upright cuts. A tilted tool cuts wider.

## Which solver

OpenNest2 or OpenNestConstructive: their parts touch exactly. Length saved, mean of ten seeds, smallest and largest in brackets:

| Parts | OpenNest2 | OpenNestConstructive | OpenNestCollision |
| --- | --- | --- | --- |
| Rectangles | 35.2 % (35.2 to 35.2) | 34.8 % (33.0 to 36.8) | 31.3 % (23.1 to 35.8) |
| Notched | 25.0 % (24.0 to 25.6) | 21.5 % (20.0 to 22.7) | 10.2 % (4.5 to 17.1) |
| Frames | 23.4 % (23.3 to 23.4) | 21.2 % (18.6 to 23.9) | 11.0 % (6.3 to 19.0) |
| Mixed | 18.7 % (16.5 to 20.3) | 16.3 % (15.1 to 17.4) | 6.7 % (0.7 to 11.3) |
| Triangles | 21.8 % (17.6 to 33.0) | 20.0 % (14.1 to 22.9) | 4.4 % (0.7 to 13.8) |
| Curved | 0.1 % (0.1 to 0.4) | 0.2 % (0.0 to 0.6) | 0.0 % (0.0 to 0.1) |

Gap 0. Two parts share an edge, so half of the length is the most that can be saved. Curved parts share almost nothing. For the jobs see [Which solver?](which_solver.md)

In code: [`on_cut_lines`](../api/reference.md#nfp_nest), with examples in [C++](../api/cpp/18_fabrication.md) and [C#](../api/csharp/18_fabrication.md).

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/cut_lines/small_cut_lines.ghx){ title="small_cut_lines.ghx" } [Grasshopper 2](files/examples_gh2/cut_lines/small_cut_lines.ghz){ title="small_cut_lines.ghz" }

<b>Larger example</b> [Grasshopper 1](files/cut_lines/cut_lines.ghx){ title="cut_lines.ghx" } [Grasshopper 2](files/examples_gh2/cut_lines/cut_lines.ghz){ title="cut_lines.ghz" }

</div>

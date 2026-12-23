# OpenNest1

The short way: curves or surfaces go straight in, no [Sheets](sheets.md) or [Geometry](geometry.md) component needed.

--8<-- "player_opennest1.html"

=== "Grasshopper 1"

    <figure class="shot pair" markdown>
    [![Screenshot of Grasshopper 1: definition with OpenNest1](img/opennest1/capture_gh1_canvas.webp)](img/opennest1/capture_gh1_canvas.webp){ target=_blank }
    [![Screenshot of Rhino: the result, baked as black hatches](img/opennest1/capture_gh1_rhino.webp)](img/opennest1/capture_gh1_rhino.webp){ target=_blank }
    </figure>

=== "Grasshopper 2"

    <figure class="shot pair" markdown>
    [![Screenshot of Grasshopper 2: definition with OpenNest1](img/opennest1/capture_gh2_canvas.webp)](img/opennest1/capture_gh2_canvas.webp){ target=_blank }
    [![Screenshot of Rhino: the result, baked as black hatches](img/opennest1/capture_gh2_rhino.webp)](img/opennest1/capture_gh2_rhino.webp){ target=_blank }
    </figure>

**Good for** quick tests, with one number for the gap. For copies, batches, attributes and rotation limits use [OpenNest2](opennest2.md).

## Inputs { .fold }

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Sheets** | Geometry | tree | Closed curves or planar surfaces, with holes. One sheet is enough: it is copied as needed. |
| **Geo** | Geometry | tree | Closed curves or planar surfaces. All branches are nested together; for batches use [OpenNest2](opennest2.md). |
| **Spacing** | Number | item | Gap between parts **and to the sheet edge**. 0 = none. _Default: 1._ |
| **Placement** | Integer | item | 0 Box, 1 Gravity, 2 Squeeze, 3 Bottom Left, as **Packing** of [OpenNest2](opennest2.md#options). _Default: 1._ |
| **Tolerance** | Number | item | Drops points that lie almost on a line, within 1 % of this value. 0 = as drawn. Notches stay. _Default: 0.1._ |
| **Rotations** | Integer | item | Even steps of 360°/n. Not a limit: the solver also lines up edges. To keep parts as drawn use [OpenNest2](opennest2.md) with a [rotation limit](geometry_srf.md#rotation-limits-per-group). _Default: 4._ |
| **Iterations** | Integer | item | Generations. More is tighter and slower. _Default: 6._ |
| **Seed** | Integer | item | Same number, same layout. _Default: 1._ |
| **Reset** | Boolean | item | True stops the solver and clears the result. _Default: false._ |
| **Run** | Boolean | item | True nests, and again when an input changes. False clears the result. _Default: false._ |
| **Input Order** | Integer | item | 0 Off, 1 Loose, 2 Strict, or the word; False and True mean Off and Loose. See [Nest in a given order](fixed_order.md). _Default: 0._ |

## Outputs { .fold }

| Parameter | Type | Description |
| --- | --- | --- |
| **Sheets** | Curve | The sheets that were used, as drawn. |
| **Geo** | Geometry | The original outlines at their place. Surfaces come back as curves: move them with **Transform**. |
| **ID** | Integer | Polygon id number |
| **Transform** | Transform | Moves and turns each part to its place. |
| **IDS** | Integer | Sheet id number, `-1` if the part did not fit. Such a part stays where you drew it. |

## Good to know { .fold }

- **Spacing** `S` equals **Offset** `S / 2` on both Geometry and Sheets in front of OpenNest2. The real gap is `S` or a little more.
- If an outline cannot be offset, those parts get **no** gap and the component shows a warning.
- Every part takes the first angle that fits. OpenNest2 compares more angles and packs tighter.
- In [Grasshopper 2](grasshopper2.md) it takes outlines without holes.
- A [part longer than the sheet](long_parts.md) is turned to the angle at which it fits.

## How Spacing works { .fold }

--8<-- "solver_spacing.html"

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/opennest1/small_opennest1.ghx){ title="small_opennest1.ghx" } [Grasshopper 2](files/examples_gh2/opennest1/small_opennest1.ghz){ title="small_opennest1.ghz" }

<b>Larger example</b> [Grasshopper 1](files/opennest1/opennest1.ghx){ title="opennest1.ghx" } [Grasshopper 2](files/examples_gh2/opennest1/opennest1.ghz){ title="opennest1.ghz" }

</div>

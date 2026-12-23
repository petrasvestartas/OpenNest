# OpenNestConstructive

Places parts one after another, each at the best free position, then improves the layout until the time is over. Feed it the
[Sheets](sheets.md) and [Geometry](geometry.md) components.

All sheets must be the **same upright rectangle**, with the same holes. For other sheets use [OpenNest2](opennest2.md) or
[OpenNestCollision](opennest_collision.md); [Which solver?](which_solver.md) compares the three.

--8<-- "constructive.html"

## Example

**Files to download:**

- [⬇ opennestconstructive.ghx](files/opennest_constructive/opennestconstructive.ghx) (Grasshopper 1)
- [⬇ opennestconstructive.ghz](files/examples_gh2/opennest_constructive/opennestconstructive.ghz) (Grasshopper 2)

<figure class="shot" markdown>
[![Rhino with two nested sheets on the left and the OpenNestConstructive definition in Grasshopper 1 on the right](img/opennest_constructive/workspace.webp)](img/opennest_constructive/workspace.webp){ target=_blank }
<figcaption markdown>The whole workspace: the nested sheets in Rhino, the definition in Grasshopper. Click a picture to see it in full size.</figcaption>
</figure>

=== "Grasshopper 1"

    <figure class="shot" markdown>
    [![Grasshopper 1 definition with Sheets, Geometry and OpenNestConstructive](img/opennest_constructive/opennestconstructive_canvas.webp)](img/opennest_constructive/opennestconstructive_canvas.webp){ target=_blank }
    <figcaption markdown>The definition is the same as for the other solvers, only **Seconds** takes the place of **Iterations**.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![Frames, rings and other parts nested on two sheets, small parts lie in the holes of larger ones](img/opennest_constructive/opennestconstructive_rhino.webp)](img/opennest_constructive/opennestconstructive_rhino.webp){ target=_blank }
    <figcaption markdown>47 parts, 6 of them with holes, on two sheets. Discs and other small parts lie in the holes and notches of the larger ones. **Offset** 5 keeps the gaps.</figcaption>
    </figure>

=== "Grasshopper 2"

    <figure class="shot" markdown>
    [![Grasshopper 2 definition with Sheets, Geometry and OpenNestConstructive](img/opennest_constructive/gh2_opennestconstructive_canvas.webp)](img/opennest_constructive/gh2_opennestconstructive_canvas.webp){ target=_blank }
    <figcaption markdown>The same parts in Grasshopper 2, with the default options.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![The same parts nested on two sheets in Grasshopper 2](img/opennest_constructive/gh2_opennestconstructive_rhino.webp)](img/opennest_constructive/gh2_opennestconstructive_rhino.webp){ target=_blank }
    <figcaption markdown>The solver works for a given time, so the layout can differ from one run to the next.</figcaption>
    </figure>

The same engine from code: [C++](../api/cpp/10_constructive.md), [C#](../api/csharp/10_constructive.md).

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Sheets** | Generic | tree | From a Sheets component. With **Batch** on, sheet branch 0 serves geometry branch 0, and so on; further geometry branches get copies of the last sheet branch, placed to the right. |
| **Geometry** | Generic | tree | From a Geometry component. Holes, copies, offset and rotation limits are used. With **Batch** on, each data-tree branch is nested as its own batch. |
| **Options** | Text | list | Optional list of "key value" lines: wire the [NestOptions](nest_options.md) component here. A line wins over the same option on the component. |
| **Seconds** | Number | item | Time the solver may use. It uses all of it. More = a denser layout or fewer sheets. 0 or less counts as 1. With several batches, every batch gets this time. _Default: 10._ |
| **Run** | Boolean | item | True nests now and again when an input changes, on a background thread with a live preview. False clears the result. ESC stops a running solve and keeps the best layout so far. _Default: false._ |

## Outputs

The same as [OpenNestCollision](opennest_collision.md#outputs). With **Batch** on and more than one geometry branch, the batch
number is the first index of the output paths.

| Parameter | Type | Description |
| --- | --- | --- |
| **Sheets** | Curve | Outlines of the sheets that were used. |
| **Borders** | Curve | Placed part outline curves. |
| **All Geo** (All Geometry) | Geometry | All placed part geometry. |
| **Transforms** | Transform | Placement transforms for each part. |
| **Sheet Id** | Integer | Index of the sheet each part landed on, `-1` if it did not fit. |
| **Sheet Txt** | Curve | Sheet-number label curves. |
| **Attributes** | Geometry | Per-part attribute geometry. |

## Options

In Grasshopper 1 they are on the component (click **Options**), in Grasshopper 2 in its input panel. The
[NestOptions](nest_options.md) component sets the same options from the canvas.

| Option | Default | Choices | Description |
| --- | --- | --- | --- |
| **Rotations** | 8 | 1 – 360 | Even steps of 360/n degrees each part may turn. 1 = parts are not turned. A part's own **Rotations** value wins: see [Rotation limits per group](geometry_srf.md#rotation-limits-per-group). |
| **Extra Angles** | On | Off · On | Also try a part drawn tilted with its smallest rectangle upright, and tilt a part that fits the sheet at none of these angles until it fits. Not used for parts with their own **Rotations** value, or when Rotations is 1. |
| **Layout Search** | On | Off · On | On: a quarter of the time builds layouts, the rest improves the best one. Off: only builds layouts, with another order of the parts every time. |
| **Seed** | 100 | 0 – 100000 | Another number gives another layout. |
| **Threads** | 2 | 1 – 32 | Processor threads that search at the same time. |
| **Element Holes** | Fill | Off · Fill | Nest smaller parts into the holes of larger ones. Holes of sheets always stay empty. |
| **Mirror** | Off | Off · On | On: parts may also be turned over. Only for material with two equal sides. |
| **Batch** | On | Off · On | See [Batches](sheets_and_clearance.md#batches). |
| **Sheet Font** | `MecSoft_Font-1 1` | — | See [Sheet numbers](sheets_and_clearance.md#sheet-numbers). |

## How long?

Eight public test jobs on equal sheets. The numbers are sheets used, the last one counted by its used length; mean of two seeds,
one thread, all parts placed. Less is better.

| Job | Parts | Sheets | 10 s | 30 s | 30 s, Layout Search off |
| --- | --- | --- | --- | --- | --- |
| puzzle_2 | 26 | 3 | 2.93 | 2.90 | 2.96 |
| puzzle_4 | 30 | 4 | 3.84 | 3.78 | 3.87 |
| puzzle_6 | 40 | 5 | 4.87 | 4.81 | 4.87 |
| swim | 48 | 3 | 2.85 | 2.86 | 3.10 |
| shirts | 99 | 3 | 2.35 | 2.33 | 2.38 |
| trousers | 64 | 3 | 2.39 | 2.33 | 2.37 |
| albano | 24 | 3 | 2.36 | 2.40 | 2.50 |
| dagli | 30 | 3 | 2.39 | 2.39 | 2.54 |
| **Mean** | | | **3.00** | **2.97** | **3.07** |

30 seconds instead of 10 save about 1 % of the material, Layout Search about 3 %.

## Messages

- **Error, all the same upright rectangle:** one of the sheets has another size, shape or hole, or is turned. Use another solver.
- **Warning, parts were not placed:** they are laid out in a row to the right of the sheets with **Sheet Id** `-1`. Add sheets, or
  allow more time. A part longer than the sheet can fit at an angle: leave its **Rotations** on the Geometry component empty. With
  a number there only those angles are tried.

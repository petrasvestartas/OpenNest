# OpenNestConstructive

Places part after part, then takes some out and puts them back better, until the time is over.

!!! warning "Equal sheets only"
    All sheets must be the same upright rectangle, with the same holes.

## How it works

--8<-- "solver_greedy.html"

It builds many layouts, each in another order and from another corner, and then improves the best one.

--8<-- "solver_improve.html"

## Try it

--8<-- "solver_live_constructive.html"

**Good for**

- many equal sheets
- small parts between and inside large ones
- a time limit: you say how long it may take

**Less good for**

- sheets of other shapes or mixed sizes
- the same layout twice: the time decides how far it gets
- a fixed order: not possible

??? note "Details"
    - **Building** takes a quarter of the time. Up to eight unfinished layouts are kept side by side, so a second-best place can still win.
    - **Improving** takes the rest: parts move to another sheet, swap, or come back at another angle. A slightly worse layout is
      sometimes kept for a while, because the way to a better one can lead through it.
    - **From code:** [C++](../api/cpp/10_constructive.md), [C#](../api/csharp/10_constructive.md).

??? note "How long?"
    Sheets used in eight public test jobs, the last one counted by its used length; mean of two seeds, one thread. Less is better.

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

## Options

In Grasshopper 1 on the component, in Grasshopper 2 in its input panel.

| Option | Default | Description |
| --- | --- | --- |
| **Rotations** | 8 | Even steps of 360°/n (1 to 360). 1 = not turned. A part's own **Rotations** value wins: see [Rotation limits](geometry_srf.md#rotation-limits-per-group). |
| **Extra Angles** | On | Also lines up parts drawn tilted, and tilts a part that fits in no other way. Not for parts with their own **Rotations**. |
| **Layout Search** | On | Off: only builds layouts, never improves one. |
| **Seed** | 100 | Another number, another layout. |
| **Threads** | 2 | Processor threads that search at the same time (1 to 32). |
| **Element Holes** | Fill | Fill: small parts go into the holes of larger ones. Sheet holes always stay empty. |
| **Mirror** | Off | On: parts may be turned over. Only for material with two equal sides. |
| **Batch** | On | On: every Geometry branch gets its own sheets. Off: all together. See [Batches](sheets_and_clearance.md#batches). |
| **Sheet Font** | `MecSoft_Font-1 1` | Font and size of the [sheet numbers](sheets_and_clearance.md#sheet-numbers). |

## Example

--8<-- "player_opennest_constructive.html"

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

## Messages

- **Error, all the same upright rectangle:** a sheet differs in size, shape or holes, or is turned. Use another solver.
- **Warning, parts were not placed:** they lie to the right of the sheets with **Sheet Id** `-1`. Add sheets or time. A part longer
  than the sheet needs an empty **Rotations** on Geometry.

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Sheets** | Generic | tree | From a [Sheets](sheets.md) component. Batches: see [Batches](sheets_and_clearance.md#batches). |
| **Geometry** | Generic | tree | From a [Geometry](geometry.md) component. |
| **Options** | Text | list | Optional: from [NestOptions](nest_options.md). Wins over the same option on the component. |
| **Seconds** | Number | item | Time to use, for every batch. It uses all of it. More = fewer sheets. 0 or less counts as 1. _Default: 10._ |
| **Run** | Boolean | item | True nests, and again when an input changes. False clears the result. ESC stops and keeps the best layout. _Default: false._ |

## Outputs

With **Batch** on and several geometry branches, the first index of every path is the batch.

| Parameter | Type | Description |
| --- | --- | --- |
| **Sheets** | Curve | Outlines of the sheets. |
| **Borders** | Curve | Outlines of the placed parts. |
| **All Geo** (All Geometry) | Geometry | All placed geometry. |
| **Transforms** | Transform | Moves and turns each part to its place. |
| **Sheet Id** | Integer | Sheet of each part, `-1` if it did not fit. |
| **Sheet Txt** | Curve | Sheet numbers as curves. |
| **Attributes** | Geometry | Attributes, moved with their parts. |

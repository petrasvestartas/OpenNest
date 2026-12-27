# OpenNestConstructive

Places part after part, then takes some out and puts them back better, until the time is over.

--8<-- "player_opennest_constructive.html"

=== "Grasshopper 1"

    <figure class="shot pair" markdown>
    [![Screenshot of Grasshopper 1: definition with OpenNestConstructive](img/opennest_constructive/capture_gh1_canvas.webp)](img/opennest_constructive/capture_gh1_canvas.webp){ target=_blank }
    [![Screenshot of Rhino: the result, baked as black hatches](img/opennest_constructive/capture_gh1_rhino.webp)](img/opennest_constructive/capture_gh1_rhino.webp){ target=_blank }
    </figure>

=== "Grasshopper 2"

    <figure class="shot pair" markdown>
    [![Screenshot of Grasshopper 2: definition with OpenNestConstructive](img/opennest_constructive/capture_gh2_canvas.webp)](img/opennest_constructive/capture_gh2_canvas.webp){ target=_blank }
    [![Screenshot of Rhino: the result, baked as black hatches](img/opennest_constructive/capture_gh2_rhino.webp)](img/opennest_constructive/capture_gh2_rhino.webp){ target=_blank }
    </figure>

**Good for** many equal sheets, small parts in the holes of large ones, and a time limit.

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Sheets** | Generic | tree | From a [Sheets](sheets.md) component. Batches: see [Batches](sheets_and_clearance.md#batches). |
| **Geometry** | Generic | tree | From a [Geometry](geometry.md) component. |
| **Options** | Text | list | Optional: from [NestOptions](nest_options.md). Wins over the same option on the component. |
| **Seconds** | Number | item | Time to use, for every batch. It uses all of it. More = fewer sheets. With 10, the search of **Fewer Sheets** comes on top; any other time holds for both. On some jobs a search for exact rows comes on top, at most as long again. _Default: 10._ |
| **Run** | Boolean | item | True nests, and again when an input changes. False clears the result. ESC stops and keeps the best layout. _Default: false._ |

## Outputs

With **Batch** on and several geometry branches, the first index of every path is the batch.

| Parameter | Type | Description |
| --- | --- | --- |
| **Sheets** | Curve | Outlines of the sheets. |
| **Borders** | Curve | Outlines of the placed parts; in Grasshopper 1 enlarged by the **Offset** of Geometry. |
| **All Geo** (All Geometry) | Geometry | All placed geometry. |
| **Transforms** | Transform | Moves and turns each part to its place. |
| **Sheet Id** | Integer | Sheet of each part, `-1` if it did not fit. |
| **Sheet Txt** | Curve | Sheet numbers as curves. |
| **Attributes** | Geometry | Attributes, moved with their parts. |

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
| **Input Order** | Off | Off, Loose or Strict: whether the parts keep your order. See [Nest in a given order](fixed_order.md). |
| **Fewer Sheets** | On | On: for equal sheets that hold up to about 13 parts each, or 30 without waste, a search after the solve tries which parts share a sheet, turned to any angle. About 30 seconds more, at most 90. **Rotations** 1, and those of Geometry, stay limits. |
| **Kerf** | 0 | Full width of the cut (model units). The parts keep at least this distance, and half of it from the sheet edge. See [Kerf](sheets_and_clearance.md#kerf). |

## Good to know

- The time decides how far it gets, so the same seed can give another layout.
- Different sheets are filled one kind after the other and share the time.
- **Warning, parts were not placed:** they lie to the right of the sheets with **Sheet Id** `-1`. Leave **Copies** on Sheets empty, or give it more time.
- **A part longer than the sheet** needs empty **Rotations** on Geometry, or 0 in Grasshopper 2: see [Parts longer than the sheet](long_parts.md).
- **From code:** [C++](../api/cpp/10_constructive.md), [C#](../api/csharp/10_constructive.md).

### How long?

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

## How it works

--8<-- "solver_greedy.html"

It builds many layouts, each in another order and from another corner, and then improves the best one.

--8<-- "solver_improve.html"

Building takes a quarter of the time, improving the rest.

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/opennest_constructive/small_opennestconstructive.ghx){ title="small_opennestconstructive.ghx" } [Grasshopper 2](files/examples_gh2/opennest_constructive/small_opennestconstructive.ghz){ title="small_opennestconstructive.ghz" }

<b>Larger example</b> [Grasshopper 1](files/opennest_constructive/opennestconstructive.ghx){ title="opennestconstructive.ghx" } [Grasshopper 2](files/examples_gh2/opennest_constructive/opennestconstructive.ghz){ title="opennestconstructive.ghz" }

</div>

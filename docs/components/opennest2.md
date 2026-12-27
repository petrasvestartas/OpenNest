# OpenNest2

Places the parts one after another, tries many orders and keeps the best layout.

--8<-- "player_opennest2.html"

=== "Grasshopper 1"

    <figure class="shot pair" markdown>
    [![Screenshot of Grasshopper 1: definition with OpenNest2](img/opennest2/capture_gh1_canvas.webp)](img/opennest2/capture_gh1_canvas.webp){ target=_blank }
    [![Screenshot of Rhino: the result, baked as black hatches](img/opennest2/capture_gh1_rhino.webp)](img/opennest2/capture_gh1_rhino.webp){ target=_blank }
    </figure>

=== "Grasshopper 2"

    <figure class="shot pair" markdown>
    [![Screenshot of Grasshopper 2: definition with OpenNest2](img/opennest2/capture_gh2_canvas.webp)](img/opennest2/capture_gh2_canvas.webp){ target=_blank }
    [![Screenshot of Rhino: the result, baked as black hatches](img/opennest2/capture_gh2_rhino.webp)](img/opennest2/capture_gh2_rhino.webp){ target=_blank }
    </figure>

**Good for** most jobs, rectangles and a [fixed order](fixed_order.md). For parts that need odd angles compare the [other solvers](which_solver.md).

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Sheets** | Generic | tree | From a [Sheets](sheets.md) component. Batches: see [Batches](sheets_and_clearance.md#batches). |
| **Geometry** | Generic | tree | From a [Geometry](geometry.md) component. |
| **Options** | Text | list | Optional: from [NestOptions](nest_options.md). Wins over the same option on the component. |
| **Iterations** | Integer | item | Generations. 10 to 40 is usual; more is tighter and slower. _Default: 10._ |
| **Run** | Boolean | item | True nests, and again when an input changes. False clears the result. ESC stops and keeps the best layout. _Default: false._ |

## Outputs

With **Batch** on and several geometry branches, the first index of every path is the batch.

| Parameter | Type | Description |
| --- | --- | --- |
| **Sheets** | Curve | Outlines of the sheets. |
| **Borders** | Curve | Outlines of the placed parts; in Grasshopper 1 enlarged by the **Offset** of Geometry. |
| **All Geo** (All Geometry) | Geometry | All placed geometry. |
| **Transforms** | Transform | Moves and turns each part to its place. |
| **Sheet Id** | Integer | Sheet of each part, `-1` if it did not fit; the part then stays where you drew it. |
| **Sheet Txt** | Curve | Sheet numbers as curves. |
| **Attributes** | Geometry | Attributes, moved with their parts. |

## Options

In Grasshopper 1 on the component, in Grasshopper 2 in its input panel.

| Option | Default | Description |
| --- | --- | --- |
| **Rotations** | 4 | Even steps of 360°/n (1 to 3600). More is slower and not always tighter. Above 1 the solver also lines up edges; 1 = not turned. A part's own **Rotations** value wins: see [Rotation limits](geometry_srf.md#rotation-limits-per-group). |
| **Packing** | Gravity | Box: compact block. Gravity: short layout. Squeeze: round heap. Bottom Left: left first, then low. |
| **Seed** | 30 | Another number, another layout. Same number, same layout. |
| **Mutation** | 10 | Chance of a change in the order or an angle, in percent. |
| **Population** | 10 | Layouts per generation. More is slower. |
| **All Rotations** | On | On: compares several angles at every placement. Off: takes the first that fits; faster, looser. |
| **Element Holes** | Fill | Fill: small parts go into the holes of larger ones. |
| **Batch** | On | On: every Geometry branch gets its own sheets. Off: all together. See [Batches](sheets_and_clearance.md#batches). |
| **Sheet Font** | `MecSoft_Font-1 1` | Font and size of the [sheet numbers](sheets_and_clearance.md#sheet-numbers). |
| **Input Order** | Off | Off, Loose or Strict: whether the parts keep your order. See [Nest in a given order](fixed_order.md). |
| **Any Sheet Order** | Off | On: the largest sheets first are tried as well. Off: the sheets are filled in your order. |
| **Fewer Sheets** | On | On: for equal sheets that hold up to about 13 parts each, or 30 without waste, a search after the solve tries which parts share a sheet, turned to any angle. About 30 seconds more, at most 90. **Rotations** 1, and those of Geometry, stay limits. |
| **Kerf** | 0 | Full width of the cut (model units). The parts keep at least this distance, and half of it from the sheet edge. See [Kerf](sheets_and_clearance.md#kerf). |

## Good to know

- **Outlines with hundreds of points** are slow: use **Simplify** on [Geometry](geometry.md).
- **A part longer than the sheet** needs empty **Rotations** on Geometry, or 0 in Grasshopper 2: see [Parts longer than the sheet](long_parts.md).
- **Angles:** up to 12 per part. Parts with an own **Rotations** value only use even steps, up to 8 at once.
- The search ends early after 30 generations without a better layout.

## How it works

--8<-- "solver_nofit.html"

Each part goes to a place where it just touches the others.

--8<-- "solver_steps.html"

The first parts take the best places, so the order matters. The solver breeds better orders.

--8<-- "solver_generations.html"

The method comes from SVGnest and Deepnest, see [Credits](../references.md).

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/opennest2/small_opennest2.ghx){ title="small_opennest2.ghx" } [Grasshopper 2](files/examples_gh2/opennest2/small_opennest2.ghz){ title="small_opennest2.ghz" }

<b>Larger example</b> [Grasshopper 1](files/opennest2/opennest2.ghx){ title="opennest2.ghx" } [Grasshopper 2](files/examples_gh2/opennest2/opennest2.ghz){ title="opennest2.ghz" }

</div>

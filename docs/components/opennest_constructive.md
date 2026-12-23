# OpenNestConstructive

Places parts one after another, each at the best free position, then improves the layout until the time is over. Feed it the
[Sheets](sheets.md) and [Geometry](geometry.md) components.

All sheets must be the **same upright rectangle**, with the same holes. For other sheets use [OpenNest2](opennest2.md) or
[OpenNestCollision](opennest_collision.md); [Which solver?](which_solver.md) compares the three.

| Good at | Weak at |
| --- | --- |
| Many equal rectangular sheets, where the last sheet counts | Sheets of different size or shape: not possible |
| Saying how long it may take, in **Seconds** | It always uses the whole time, also for easy jobs |
| Large parts mixed with small ones, parts in holes | The same seed can give another layout: the time decides how far it gets |
| Parts that may be turned over (**Mirror**) | A fixed order of the parts: not possible |

[How it works](#how-it-works) shows the solver step by step, and you can [try it here](#try-it) without Rhino.

--8<-- "constructive.html"

## Example

<!-- player:opennest_constructive -->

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

## How it works

Somebody who loads a car puts in the large suitcases first, each into the best corner that is left. If the last bag does not
fit, one takes a few things out and tries again. The solver does the same.

### 1. The best place for one part

The solver starts from one corner of the sheet. For the next part it looks at every angle, and for every angle at all places where the
part touches others or the edge (see [no-fit polygon](opennest2.md#where-can-a-part-go)). It takes the place where the part reaches
least far into the sheet. That keeps the rest of the sheet free in one piece.

--8<-- "solver_greedy.html"

One such pass is quick, but it only sees the next part and never looks back.

### 2. Not one layout, but many

For the first quarter of the time the solver builds one layout after another, each time in another way:

- another **order**: by area, by length, by both, or shuffled a little;
- another **corner** to start from;
- several **unfinished layouts at once**: it keeps up to eight and tries the next four parts on each. So a place that looks
  second best now can still win later.

The best layout needs the fewest sheets. With the same number of sheets, the one with the emptier last sheet wins.

### 3. Improve the best one

The other three quarters go into the **layout search**. It takes the best layout and changes it: a part moves to another sheet, two
parts change places, a few are taken out and put back in another order or at another angle. Most changes make things worse and are thrown
away. A slightly worse layout is sometimes kept for a while, because the way to a better one can lead through it.

--8<-- "solver_improve.html"

Switch **Layout Search** off and the solver spends all its time on step 2.

### Try it

--8<-- "solver_live_constructive.html"

Some things to look for:

- Give it 2 seconds, then 20. The first layout is there at once; the rest of the time improves it.
- Add discs. They go into the frames and between the larger parts.
- Run it twice with the same seed. The layouts can differ.

### What to change first

| You want | Change |
| --- | --- |
| One sheet less | **Seconds** 30 or 60, then **Threads** up to the number of your processor cores |
| A quick look | **Seconds** 2 |
| Parts along the grain | The part's own **Rotations** on Geometry: 1 or 2 |
| Less offcut with a material that looks the same on both sides | **Mirror** on |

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
| **Layout Search** | On | Off · On | See [Improve the best one](#3-improve-the-best-one). On: a quarter of the time builds layouts, the rest improves the best one. Off: only builds layouts, with another order of the parts every time. |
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

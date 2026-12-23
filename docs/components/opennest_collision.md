# OpenNestCollision

Lets the parts overlap at first, then pushes them apart while the sheet gets narrower. Packs tightly, because all parts can give
way together. Feed it the [Sheets](sheets.md) and [Geometry](geometry.md) components.

| Good at | Weak at |
| --- | --- |
| Curved and irregular parts that may turn to any angle | Parts that should share an edge: they end close together, but not exactly touching |
| One full sheet or a long strip | Rectangles: [OpenNest2](opennest2.md) has a packer for them |
| Finding layouts that no fixed order would give | A fixed order of the parts: not possible |
| | An early stop can leave parts over; it needs its iterations |

[How it works](#how-it-works) shows the solver step by step, and you can [try it here](#try-it) without Rhino.
[Which solver?](which_solver.md) compares it with the others.

!!! tip "Recommended settings (single start, one sheet)"
    **Iterations 4000**, **Rotations 3600**, **Starts 1**, **Poles 48**, **Compact Bottom-Left**. These are the
    defaults. If a run spills onto a second sheet, change the **Seed** and run again. (Fewer Poles is faster but
    can pack worse.)

## Example

<!-- player:opennest_collision -->

**Files to download:**

- [⬇ opennestcollision.ghx](files/opennest_collision/opennestcollision.ghx) (Grasshopper 1)
- [⬇ opennest_collsions.ghz](files/examples_gh2/opennest_collision/opennest_collsions.ghz) (Grasshopper 2)

<figure class="shot" markdown>
[![Rhino with nested curved parts on the left and the OpenNestCollision definition in Grasshopper 1 on the right](img/opennest_collision/workspace.webp)](img/opennest_collision/workspace.webp){ target=_blank }
<figcaption markdown>The whole workspace: the nested sheets in Rhino, the definition in Grasshopper. Click a picture to see it in full size.</figcaption>
</figure>

=== "Grasshopper 1"

    <figure class="shot" markdown>
    [![Grasshopper 1 definition with Sheets, Geometry and OpenNestCollision](img/opennest_collision/opennestcollision_canvas.webp)](img/opennest_collision/opennestcollision_canvas.webp){ target=_blank }
    <figcaption markdown>The definition is the same as for OpenNest2, only the solver differs. **Iterations** is 10000.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![48 curved parts nested tightly on two sheets](img/opennest_collision/opennestcollision_rhino.webp)](img/opennest_collision/opennestcollision_rhino.webp){ target=_blank }
    <figcaption markdown>48 curved parts. They turn to any angle and lie inside each other's curves. No **Offset** is set, so the parts nearly touch.</figcaption>
    </figure>

=== "Grasshopper 2"

    <figure class="shot" markdown>
    [![Grasshopper 2 definition with Sheets, Geometry and OpenNestCollision](img/opennest_collision/gh2_opennest_collsions_canvas.webp)](img/opennest_collision/gh2_opennest_collsions_canvas.webp){ target=_blank }
    <figcaption markdown>The same parts in Grasshopper 2, with the default options.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![48 curved parts nested tightly on two sheets](img/opennest_collision/gh2_opennest_collsions_rhino.webp)](img/opennest_collision/gh2_opennest_collsions_rhino.webp){ target=_blank }
    <figcaption markdown>The first sheet is full, the rest of the parts are on the second one.</figcaption>
    </figure>

## How it works

OpenNest2 never allows an overlap. This solver starts with overlaps and removes them, like people who squeeze into a lift and
shuffle until everybody has room.

### 1. How much do two parts overlap?

To push parts apart, the solver must know which of two bad positions is less bad. A yes or no is not enough, it needs a number.
Each part is filled with circles, up to 48 (**Poles**). Where circles of two parts cross, the depth of the crossing is counted.
The sum tells how deep the parts are in each other.

--8<-- "solver_circles.html"

Circles are only used for this number. Whether two parts really touch is checked with their exact outlines.

### 2. Push apart, press together

1. All parts are laid on a long strip, the largest first, without overlaps.
2. The end of the strip moves in by a tiny step, 0.1 %. Parts that stick out are pushed in, so some overlap now.
3. The overlapping parts move, one after another. Each one tries 50 random places all over the strip and 25 near its own place,
   at any angle. The best three are improved in small steps, and the best of them is taken.
4. Two parts that stay stuck together count more in every round. So sooner or later one of them has to go somewhere else.
5. No overlap left? Then this is the new best layout, and the strip gets shorter again. If it does not work after many
   rounds, the solver goes back to the best layout, swaps two large parts and tries again.

--8<-- "solver_squeeze.html"

Look at the lower curve: the overlap jumps up with every shorter strip and is then worked down to zero. The last bits of length
take most of the rounds. That is why **Iterations** is high, 4000 by default.

### 3. From the strip to your sheets

The solver fills one sheet, then the next one with the parts that are left. As soon as the parts fit the sheet it stops pressing
and goes on. [Fit](#fit-one-sheet-or-all-parts) offers other plans, for example one sheet as full as possible. At the end parts slide towards the
corner (**Compact**), small parts move into holes and gaps, and every pair of parts is checked once more with exact outlines.

### Try it

--8<-- "solver_live_collision.html"

Some things to look for:

- Watch the first seconds: parts jump far at the start and only shiver at the end.
- Turn **Iterations** down to 250. The solver ends early, and the layout is looser.
- Parts end at odd angles. If the material has a grain, limit the angle with **Rotations** on Geometry.

### What to change first

| You want | Change |
| --- | --- |
| One sheet less | Another **Seed**, or **Starts** 4: four seeds, the best is kept. Then more **Iterations**. |
| One sheet as full as possible | **Fit**: One sheet |
| Several equal sheets | **Fit**: global bin pack works on all sheets together |
| A faster result | Fewer **Iterations**, **Simplify** on Geometry |

!!! note "Same seed, same layout?"
    Yes, on the same computer. The solver tries several variants of every round at the same time, one per free processor core, and
    takes the best. A computer with another number of cores gets another layout from the same seed.

The method comes from the research project sparrow; see [Credits](../references.md).

## Fit: one sheet or all parts

--8<-- "fit_modes.html"

## Messages

The solver pushes overlapping parts apart, so it checks the finished layout and reports what it finds:

- **Error, pairs of parts overlap:** do not cut this layout. Let the solve finish, raise **Iterations**, or use [OpenNest2](opennest2.md).
- **Warning, parts did not fit:** they are laid out in a row to the right of the sheets with **Sheet Id** `-1`. Add sheets.
- **Remark, every part is a rectangle:** use [OpenNest2](opennest2.md), which has a dedicated rectangle packer.

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Sheets** | Generic | tree | From the OpenNest tab, use a Sheets component. With **Batch** on, sheet branch 0 serves geometry branch 0, and so on; further geometry branches get copies of the last sheet branch, placed to the right. |
| **Geometry** | Generic | tree | From the OpenNest tab, use a Geometry component. With **Batch** on, each data-tree branch is nested as its own batch. |
| **Options** | Text | list | Optional list of "key value" option strings — wire the [NestOptions](nest_options.md) component here. Each line overrides the matching on-canvas option row below; unwired keys keep their on-canvas value. |
| **Iterations** | Integer | item | Number of rounds of [pushing apart](#2-push-apart-press-together). More packs tighter and takes longer. 500 is enough for a rough look. _Default: 4000._ |
| **Run** | Boolean | item | Wire a Boolean Toggle. TRUE = solve now and re-solve when an input changes (background thread, live preview); FALSE = output nothing and clear the previous result (blank outputs + cleared preview). ESC stops a running solve but keeps the partial result while Run is held TRUE. _Default: false._ |

## Outputs

With **Batch** on and more than one geometry branch, the batch number is the first index of the output paths.

| Parameter | Type | Description |
| --- | --- | --- |
| **Sheets** | Curve | Sheet outline polylines used for nesting. |
| **Borders** | Curve | Placed part outline curves. |
| **All Geo** (All Geometry) | Geometry | All placed part geometry. |
| **Transforms** | Transform | Placement transforms for each part. |
| **Sheet Id** | Integer | Index of the sheet each part landed on, `-1` if it did not fit. |
| **Sheet Txt** | Curve | Sheet-number label curves. |
| **Attributes** | Geometry | Per-part attribute geometry. |

## Options

In Grasshopper 2 these settings are in the input panel of the component. In Grasshopper 1 they are on-canvas settings shown on the component body (zoom in on the component to reveal the widgets, or right-click). The [NestOptions](nest_options.md) component sets the same options from the canvas.

| Option | Type | Default | Range / Choices | Description |
| --- | --- | --- | --- | --- |
| **Rotations** | Number | 3600 | 1 – 3600 | For parts without a limit this is the number of start angles; they can end at any angle. A part's own **Rotations** value wins: see [Rotation limits per group](geometry_srf.md#rotation-limits-per-group). |
| **Seed** | Number | 100 | 0 – 100000 | Start number of the random choices. Try another one if a few parts spill onto one more sheet. |
| **Starts** | Number | 1 | 1 – 64 | Runs this many seeds and keeps the densest layout. Stops as soon as one needs a single sheet. |
| **Element Holes** | Choice | Fill | Off · Fill · Fill First | Nest small **parts** into larger parts' holes. **Fill** = after the main nest; **Fill First** = pre-pack into holes before nesting (sometimes tighter). Sheet holes are always kept clear automatically. |
| **Poles** | Number | 48 | 4 – 64 | Circles per part that measure the overlap. More describe thin and notched parts better; fewer are faster. |
| **Compact** | Choice | Bottom-Left | Off · Bottom-Left · Multi | Post-pack tightening slide. **Bottom-Left** slides parts down-then-left; **Multi** slides from several directions. |
| **Fit** | Choice | All parts (fewest sheets) | One sheet (max fill) · All parts (fewest sheets) · All parts (global bin pack) · All parts (group & fill) | **One sheet** fills a single sheet; the other parts are laid out **outside**. The three **All parts** choices place everything and differ in how they save sheets: see [Fit](sheets_and_clearance.md#fit). |
| **Batch** | Choice | On | Off · On | Only matters when Geometry has several data-tree branches. **On**: each branch is nested on its own sheets. **Off**: everything is nested together. See [Batches](sheets_and_clearance.md#batches). |
| **Sheet Font** | Text | `MecSoft_Font-1 1` | — | Sheet number: font name and text size. See [Sheet numbers](sheets_and_clearance.md#sheet-numbers). |

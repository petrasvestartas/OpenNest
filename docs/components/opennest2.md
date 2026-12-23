# OpenNest2

Places the parts one after another, again and again in different orders, and keeps the best layout. A good first choice for
most jobs. Feed it the [Sheets](sheets.md) and [Geometry](geometry.md) components.

| Good at | Weak at |
| --- | --- |
| Parts that touch exactly, along whole edges | Turning parts to any angle: it tries a limited number of angles |
| Any sheet shape, sheets of different sizes, sheets with holes | Very tight jobs, where all parts together must give way a little |
| A fixed order of the parts | Outlines with hundreds of points: they make it slow |
| Rectangles: they have their own packer and are done at once | |

[How it works](#how-it-works) shows the solver step by step, and you can [try it here](#try-it) without Rhino.
[Which solver?](which_solver.md) compares it with the others.

## Example

<!-- player:opennest2 -->

**Files to download:**

- [⬇ opennest2.ghx](files/opennest2/opennest2.ghx) (Grasshopper 1)
- [⬇ order_of_parts.ghx](files/opennest2/order_of_parts.ghx) (Grasshopper 1), explained in [Keep Order and Input Order](sheets_and_clearance.md#keep-order-and-input-order)
- [⬇ opennest2.ghz](files/examples_gh2/opennest2/opennest2.ghz) (Grasshopper 2)

<figure class="shot" markdown>
[![Rhino with one nested sheet on the left and the OpenNest2 definition in Grasshopper 1 on the right](img/opennest2/workspace.webp)](img/opennest2/workspace.webp){ target=_blank }
<figcaption markdown>The whole workspace: the nested sheet in Rhino, the definition in Grasshopper. Click a picture to see it in full size.</figcaption>
</figure>

=== "Grasshopper 1"

    <figure class="shot" markdown>
    [![Grasshopper 1 definition with Sheets, Geometry and OpenNest2](img/opennest2/opennest2_canvas.webp)](img/opennest2/opennest2_canvas.webp){ target=_blank }
    <figcaption markdown>[Sheets](sheets.md) and [Geometry](geometry.md) feed the solver. The panels give every part its own number of **Copies** and its own **Rotations** limit.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![80 parts nested on one sheet](img/opennest2/opennest2_rhino.webp)](img/opennest2/opennest2_rhino.webp){ target=_blank }
    <figcaption markdown>80 parts on one sheet. Small parts also fill the hole of the frame. No **Offset** is set, so the parts touch.</figcaption>
    </figure>

=== "Grasshopper 2"

    <figure class="shot" markdown>
    [![Grasshopper 2 definition with Sheets, Geometry and OpenNest2](img/opennest2/gh2_opennest2_canvas.webp)](img/opennest2/gh2_opennest2_canvas.webp){ target=_blank }
    <figcaption markdown>The same parts in Grasshopper 2. The sliders set **Copies**; the last one sets **Offset** to 10.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![Parts nested on two sheets with gaps between them](img/opennest2/gh2_opennest2_rhino.webp)](img/opennest2/gh2_opennest2_rhino.webp){ target=_blank }
    <figcaption markdown>The last few parts need a second sheet. With **Offset** 10 on Geometry, the parts are at least 20 apart.</figcaption>
    </figure>

!!! tip "A part longer than the sheet"
    Leave its **Rotations** empty (Grasshopper 1) or 0 (Grasshopper 2): see [Parts longer than the sheet](long_parts.md).

--8<-- "batch.html"

## How it works

The solver answers two questions. Where can this part go? And in which order should the parts be placed?

### Where can a part go?

Think of the part as a stamp with one marked point. Slide it once around a part that already lies on the sheet, always touching
it. The marked point draws a closed line: the **no-fit polygon**.

- Point outside the line: the parts are apart.
- Point on the line: the parts touch.
- Point inside the line: the parts overlap.

So a question about two shapes becomes a question about one point. That is quick and exact, also for notches.

--8<-- "solver_nofit.html"

The solver joins the no-fit polygons of all placed parts and cuts them out of the area in which the part stays on the sheet.
What is left is the allowed area. If a placed part has a hole and **Element Holes** is on, the places inside the hole are added.
Every no-fit polygon is kept and used again, because the same two parts meet many times.

### Which place is taken?

Only the edge of the allowed area is interesting, because there the part touches something. The solver compares the corners of
this area and two points on each of its edges. It does this for several angles and takes the place with the lowest score. **Packing**
sets the score:

| Packing | The score | What you get |
| --- | --- | --- |
| **Gravity** | Twice the width of all placed parts, plus their height | Parts gather at the left edge of the sheet |
| **Box** | The area of the rectangle around all placed parts | A compact block in the corner |
| **Squeeze** | The area inside a rubber band around all placed parts | A round, dense heap |
| **Bottom Left** | No score: as far left as possible, then as low as possible | Columns from the left |

With Gravity and Box, places with almost the same score are decided by contact: the place where the part touches the others along
the longest line wins.

--8<-- "solver_steps.html"

A part that fits on no open sheet starts a new one. Later parts still try the earlier sheets first, so small parts fill gaps there.

### Which order is best?

Large parts first is a good start, but rarely the best order. The solver searches with a **genetic algorithm**, which copies the
idea of breeding:

1. The first layout uses the order from large to small. The others start as copies of it with a few changes. Together they are
   the first **population**, 10 layouts by default.
2. Every layout is built part by part, as above, and gets a score. Fewer sheets always count more than anything else.
   Then a short and low layout is better.
3. The best layout stays. The others are replaced by children of two good layouts: one part of the order comes from the first
   parent, the rest from the second. An order that was tried before is changed until it is new.
4. **Mutation** changes the children a little: neighbours in the order swap places, a part moves to another place in the order, parts get another angle.
5. Then it starts again at 2. One round is a **generation**, and **Iterations** is the number of generations.

--8<-- "solver_generations.html"

Watch the sheet count: the first layouts need two sheets, a later one needs a single sheet. The solver stops early when all parts
are placed and 30 generations brought nothing better.

### Angles

A part does not only turn in even steps. With **All Rotations** on, each part tries up to 12 angles at every placement (8 with its own **Rotations** number): the angle
of the current order, the angles at which its longest edge or its smallest rectangle lies straight, and steps of
360° / **Rotations** closest to them. A part with its own **Rotations** number keeps strictly to these steps.

If a part fits the sheet at none of these angles, the solver looks for an angle at which it does. See
[Parts longer than the sheet](long_parts.md).

### Try it

--8<-- "solver_live_opennest2.html"

Some things to look for:

- Set **Iterations** to 1 and then to 40. The gain is large at first and small later.
- Change only the **Seed**. The layout changes, and sometimes the number of sheets.
- Set **Rotations** to 1. The parts still turn, because the solver also lines up their edges.
- **Order**, *As listed*, places the parts in the order of the pictures. It usually costs material. See
  [Fixed order](fixed_order.md).

### What to change first

| You want | Change |
| --- | --- |
| A tighter layout | **Iterations** 20 to 40, then **Rotations** 8. Try two or three **Seeds**. |
| A faster result | **Simplify** on Geometry, for curved parts. Then fewer **Iterations**. |
| Straight rows, easy to cut | **Packing** Bottom Left |
| One free strip that you can keep | **Packing** Gravity |
| Parts along the grain | The part's own **Rotations** on Geometry: 1 or 2 |

The method comes from SVGnest and Deepnest; see [Credits](../references.md).

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Sheets** | Generic | tree | From the OpenNest tab, use a Sheets component. With **Batch** on, sheet branch 0 serves geometry branch 0, and so on; further geometry branches get copies of the last sheet branch, placed to the right. |
| **Geometry** | Generic | tree | From the OpenNest tab, use a Geometry component. With **Batch** on, each data-tree branch is nested as its own batch. |
| **Options** | Text | list | Optional list of "key value" option strings — wire the [NestOptions](nest_options.md) component here. Each line overrides the matching on-canvas option row below; unwired keys keep their on-canvas value. |
| **Iterations** | Integer | item | Number of generations, see [Which order is best?](#which-order-is-best). 10 to 40 is usual. The orange preview shows the best layout so far; ESC stops and keeps it. _Default: 10._ |
| **Run** | Boolean | item | Wire a Boolean Toggle. TRUE = solve now and re-solve when an input changes (background thread, live preview); FALSE = output nothing and clear the previous result (blank outputs + cleared preview). ESC stops a running solve but keeps the partial result while Run is held TRUE. _Default: false._ |

## Outputs

With **Batch** on and more than one geometry branch, the batch number is the first index of the output paths.

| Parameter | Type | Description |
| --- | --- | --- |
| **Sheets** | Curve | Polylines representing sheets. |
| **Borders** | Curve | Placed part outline curves. |
| **All Geo** (All Geometry) | Geometry | All placed geometry, grouped per sheet. |
| **Transforms** | Transform | Move/rotate transform placing each part. |
| **Sheet Id** | Integer | Index of the sheet each part landed on, counted through the **Sheets** output, `-1` if it did not fit. Such a part stays where you drew it. |
| **Sheet Txt** | Curve | Sheet-number labels as text curves. |
| **Attributes** | Geometry | Attribute geometry carried with each part. |

## Options

In Grasshopper 2 these settings are in the input panel of the component. In Grasshopper 1 they are on-canvas settings shown on the component body (zoom in on the component to reveal the widgets, or right-click). The [NestOptions](nest_options.md) component sets the same options from the canvas.

| Option | Type | Default | Range / Choices | Description |
| --- | --- | --- | --- | --- |
| **Rotations** | Number | 4 | 1 – 3600 | Even steps of 360°/n that each part may turn. 8 often packs tighter than 4 and takes longer. The solver also tries [angles that line up edges](#angles), so 1 does **not** keep a part as drawn; use the part's own limit for that. A part's own **Rotations** value wins: see [Rotation limits per group](geometry_srf.md#rotation-limits-per-group). |
| **Packing** | Choice | Gravity | Box · Gravity · Squeeze · Bottom Left | Which place is best for a part. **Gravity**: keep the layout short, then low. **Box**: smallest rectangle around all parts. **Squeeze**: smallest rubber band around all parts. **Bottom Left**: as far left as possible, then as low as possible. See [Which place is taken?](#which-place-is-taken) |
| **Seed** | Number | 30 | 0 – 100000 | Start number of the random choices. The same number gives the same layout, another one a new try. |
| **Mutation** | Number | 10 | 0 – 100 | Chance, in percent, that a part swaps places with the next one in the order, and that it gets another angle. |
| **Population** | Number | 10 | 1 – 100000 | Layouts per generation. More layouts search wider and take longer. |
| **All Rotations** | Choice | On | Off · On | **On**: compares up to 12 angles for every part at every placement. **Off**: takes the first angle that fits; faster and looser. |
| **Element Holes** | Choice | Fill | Off · Fill | Nest smaller parts **inside** larger parts' holes. |
| **Batch** | Choice | On | Off · On | Only matters when Geometry has several data-tree branches. **On**: each branch is nested on its own sheets. **Off**: everything is nested together. See [Batches](sheets_and_clearance.md#batches). |
| **Sheet Font** | Text | `MecSoft_Font-1 1` | — | Sheet number: font name and text size. See [Sheet numbers](sheets_and_clearance.md#sheet-numbers). |
| **Input Order** | Choice | Off | Off · On | **On**: parts are placed one after another in the order you supply them; only rotation and position are optimised. Usually packs less tightly. **Off**: the solver chooses the order. See [Fixed order](fixed_order.md). |

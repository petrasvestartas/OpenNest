# OpenNest2

Nests parts onto sheets with the no-fit-polygon genetic solver, keeping each part's attributes. Feed it the Sheets and Geometry components.

## Example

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
    [![80 coloured parts nested on one sheet](img/opennest2/opennest2_rhino.webp)](img/opennest2/opennest2_rhino.webp){ target=_blank }
    <figcaption markdown>80 parts on one sheet. Small parts also fill the hole of the frame. No **Offset** is set, so the parts touch.</figcaption>
    </figure>

=== "Grasshopper 2"

    <figure class="shot" markdown>
    [![Grasshopper 2 definition with Sheets, Geometry and OpenNest2](img/opennest2/gh2_opennest2_canvas.webp)](img/opennest2/gh2_opennest2_canvas.webp){ target=_blank }
    <figcaption markdown>The same parts in Grasshopper 2. The sliders set **Copies**; the last one sets **Offset** to 10.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![Coloured parts nested on two sheets with gaps between them](img/opennest2/gh2_opennest2_rhino.webp)](img/opennest2/gh2_opennest2_rhino.webp){ target=_blank }
    <figcaption markdown>The last few parts need a second sheet. With **Offset** 10 on Geometry, the parts are at least 20 apart.</figcaption>
    </figure>

!!! tip "A part longer than the sheet"
    Leave its **Rotations** empty (Grasshopper 1) or 0 (Grasshopper 2): see [Parts longer than the sheet](long_parts.md).

--8<-- "batch.html"

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Sheets** | Generic | tree | From the OpenNest tab, use a Sheets component. With **Batch** on, sheet branch 0 serves geometry branch 0, and so on; further geometry branches get copies of the last sheet branch, placed to the right. |
| **Geometry** | Generic | tree | From the OpenNest tab, use a Geometry component. With **Batch** on, each data-tree branch is nested as its own batch. |
| **Options** | Text | list | Optional list of "key value" option strings — wire the [NestOptions](nest_options.md) component here. Each line overrides the matching on-canvas option row below; unwired keys keep their on-canvas value. |
| **Iterations** | Integer | item | GA generations to evolve. Each generation evaluates the whole population and keeps the best, so the result improves over generations. ~10-40 typical (a live orange preview tightens as it runs; press ESC to stop and keep the best). Pair with the 'population' option (default 10). _Default: 10._ |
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

In Grasshopper 2 these settings are in the input panel of the component. In Grasshopper 1 they are on-canvas settings shown on the component body (zoom in on the component to reveal the widgets, or right-click). They tune *how* the genetic solver packs; the inputs above are *what* it packs. The [NestOptions](nest_options.md) component sets the same options from the canvas.

| Option | Type | Default | Range / Choices | Description |
| --- | --- | --- | --- | --- |
| **Rotations** | Number | 4 | 1 – 3600 | Orientations each part may try (360°/n). Default 4 = faster; raise it (e.g. 8) for tighter packing. The solver also tries angles that line up a part's longest edge, so 1 does **not** keep a part as drawn; use the part's own limit for that. A part's own **Rotations** value wins: see [Rotation limits per group](geometry_srf.md#rotation-limits-per-group). |
| **Packing** | Choice | Gravity | Box · Gravity · Squeeze · Bottom Left | How parts are pulled together. **Box**: smallest bounding rectangle. **Gravity**: compact towards one side of the sheet. **Squeeze**: smallest convex hull around all parts. **Bottom Left**: every part as far left as possible, then as low as possible. |
| **Seed** | Number | 30 | 0 – 100000 | Random seed (same seed = same result). |
| **Mutation** | Number | 10 | 0 – 100 | GA mutation rate. |
| **Population** | Number | 10 | 1 – 100000 | GA population size — candidates evaluated per generation. |
| **All Rotations** | Choice | On | Off · On | Try several orientations at every placement for tighter packing. Limited to 8 so that a large **Rotations** value cannot hang the solver. |
| **Element Holes** | Choice | Fill | Off · Fill | Nest smaller parts **inside** larger parts' holes. |
| **Batch** | Choice | On | Off · On | Only matters when Geometry has several data-tree branches. **On**: each branch is nested on its own sheets. **Off**: everything is nested together. See [Batches](sheets_and_clearance.md#batches). |
| **Sheet Font** | Text | `MecSoft_Font-1 1` | — | Sheet number: font name and text size. See [Sheet numbers](sheets_and_clearance.md#sheet-numbers). |
| **Input Order** | Choice | Off | Off · On | **On**: parts are placed one after another in the order you supply them; only rotation and position are optimised. Usually packs less tightly. **Off**: the solver chooses the order. See [Input order](sheets_and_clearance.md#input-order). |

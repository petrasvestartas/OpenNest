# OpenNestCollision

Nests parts onto sheets with the physics collision solver - packs tightly and can fill part cavities. Feed it the Sheets and Geometry components.

!!! tip "Recommended settings (single start, one sheet)"
    **Iterations 4000**, **Rotations 3600**, **Starts 1**, **Poles 48**, **Compact Bottom-Left**. These are the
    defaults. If a run spills onto a second sheet, change the **Seed** and run again. (Fewer Poles is faster but
    can pack worse; a single high-rotation start is what closes the pack — no multi-start needed.)

## Example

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
| **Iterations** | Integer | item | Relaxation rounds; higher packs tighter but is slower. ~4000 = the tight all-on-one-sheet pack; lower for a quick rough preview. _Default: 4000._ |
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

In Grasshopper 2 these settings are in the input panel of the component. In Grasshopper 1 they are on-canvas settings shown on the component body (zoom in on the component to reveal the widgets, or right-click). They tune *how* the solver packs; the inputs above are *what* it packs. The [NestOptions](nest_options.md) component sets the same options from the canvas.

| Option | Type | Default | Range / Choices | Description |
| --- | --- | --- | --- | --- |
| **Rotations** | Number | 3600 | 1 – 3600 | Orientations each part may try. More = tighter pack, slower. For parts without a limit this is the number of start angles; they can end at any angle. A part's own **Rotations** value wins: see [Rotation limits per group](geometry_srf.md#rotation-limits-per-group). |
| **Seed** | Number | 100 | 0 – 100000 | Random seed. Change it if a run spills onto a 2nd sheet, then re-run. |
| **Starts** | Number | 1 | 1 – 64 | Multi-start: run this many seeds and keep the densest; stops early at the first single-sheet result. 1 = single run (recommended with high Rotations). |
| **Element Holes** | Choice | Fill | Off · Fill · Fill First | Nest small **parts** into larger parts' holes. **Fill** = after the main nest; **Fill First** = pre-pack into holes before nesting (sometimes tighter). Sheet holes are always kept clear automatically. |
| **Poles** | Number | 48 | 4 – 64 | Inscribed circles per part used for collision tests. More = more accurate (cleaner pack); fewer = faster but can pack worse. |
| **Compact** | Choice | Bottom-Left | Off · Bottom-Left · Multi | Post-pack tightening slide. **Bottom-Left** slides parts down-then-left; **Multi** slides from several directions. |
| **Fit** | Choice | All parts (fewest sheets) | One sheet (max fill) · All parts (fewest sheets) · All parts (global bin pack) · All parts (group & fill) | **One sheet** fills a single sheet; the other parts are laid out **outside**. The three **All parts** choices place everything and differ in how they save sheets: see [Fit](sheets_and_clearance.md#fit). |
| **Batch** | Choice | On | Off · On | Only matters when Geometry has several data-tree branches. **On**: each branch is nested on its own sheets. **Off**: everything is nested together. See [Batches](sheets_and_clearance.md#batches). |
| **Sheet Font** | Text | `MecSoft_Font-1 1` | — | Sheet number: font name and text size. See [Sheet numbers](sheets_and_clearance.md#sheet-numbers). |

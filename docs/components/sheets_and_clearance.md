# Sheets, clearance and holes

How the solvers use several sheets, keep a gap between parts, group parts and fill holes.
The figures on this page are real solver output on made-up parts.

## How many sheets

Set the number of sheets on the [Sheets](sheets.md) component. **Copies** is the *total* number of sheets: with two
different outlines and Copies = 6 you get each outline three times, in turn.

Sheets do not have to be rectangles and may have holes, which stay empty. Only
[OpenNestConstructive](opennest_constructive.md) needs identical upright rectangles.

If the parts do not fit on your sheets:

| Solver | What happens |
| --- | --- |
| [OpenNest2](opennest2.md) | Left-over parts stay where you drew them, with **Sheet Id** `-1` |
| [OpenNestCollision](opennest_collision.md), [OpenNestConstructive](opennest_constructive.md) | Left-over parts are laid out to the right of the sheets, with **Sheet Id** `-1` |
| [OpenNest1](opennest1.md) and the [Rhino command](../rhino/index.md) | Your set of sheets is copied to the right, as often as the area of the parts needs |

### Sheet numbers

OpenNest2, OpenNestCollision and OpenNestConstructive write a number on every sheet (output **Sheet Txt**). The **Sheet Font** option is a font
name without spaces, then the text size:

- above 0: the number is at the top right corner of the sheet;
- below 0, for example `MecSoft_Font-1 -1`: it is in the largest free circle of the sheet;
- 0: no number.

## Fit

**Fit** is an option of [OpenNestCollision](opennest_collision.md). It decides what the solver aims for.

| Choice | Value | What it does | Use it when |
| --- | --- | --- | --- |
| **One sheet (max fill)** | 1 | Fills a single sheet as full as it can. The other parts stay outside. | You want one full sheet now |
| **All parts (fewest sheets)** | 0 | Fills sheet 1, then sheet 2, and so on. The default. | You want a result quickly |
| **All parts (global bin pack)** | 2 | Works on all sheets together to save one. Needs equal sheets and at least 500 iterations; otherwise it behaves like *fewest sheets*. | Sheets are equal and time allows |
| **All parts (group & fill)** | 3 | First decides which large parts share a sheet, then packs every sheet with the long and small parts. Works with mixed sheet sizes, sheet holes and irregular sheets. Slower: it runs several packs on 4 threads. | Few large parts decide the sheet count |

--8<-- "fit_modes.html"

Global bin pack and group & fill need release 2.97 or later. Update OpenNest if you do not see them.

## Batches

A **batch** is a set of parts that must stay together, for example one order.
[OpenNest2](opennest2.md), [OpenNestCollision](opennest_collision.md) and [OpenNestConstructive](opennest_constructive.md) have a **Batch** option, on by default.

- Wire several Geometry objects, one per data-tree branch. [Geometry (Surfaces)](geometry_srf.md) makes one per branch;
  [Geometry](geometry.md) always makes a single one.
- Each branch is nested on its own sheets: geometry branch 0 uses sheet branch 0, branch 1 uses sheet branch 1. If there
  are fewer sheet branches, every further batch gets a copy of the last one, placed to the right of all sheets. Layouts
  of different batches therefore never share a sheet.
- A batch may use several sheets if its sheet branch has several.
- To limit the sheets to those you have, give **every batch its own sheet branch**. The copies are extra sheets.
- All three work this way. Up to release 2.96 the layouts of batches that shared a sheet branch lay on top of each
  other.
- With a single branch, or with **Batch** off, everything is nested together.

--8<-- "batch.html"

The Grasshopper 2 components show the option but do not use it yet.

## Input order

[OpenNest1](opennest1.md), [OpenNest2](opennest2.md) and the NFP engine of the [Rhino command](../rhino/index.md) can keep
the order in which you supply the parts. The option is **Input Order**, off by default.
[Nest in a given order](fixed_order.md) shows it step by step.

- **Off:** the solver chooses the order that packs best.
- **On:** parts are placed one after another in your order, all copies of one part together. Only rotation and position
  are optimised.

With the option on:

- A later part may still fill a gap on an earlier sheet, so the sheets do not strictly follow the order.
- A part that fits nowhere is left out, and the solver goes on with the next one.
- The parts usually pack less tightly.
- With **Batch** on, the order holds within each batch.

!!! tip "Large parts first"
    If the order is free, leave the option off. If you switch it on but only some parts must come first, sort the rest from
    large to small: small parts can still go into the gaps between large ones, but a large part placed late often needs a
    new sheet.

OpenNestCollision and OpenNestConstructive do not have this option.

### Keep Order and Input Order

Two settings have similar names and do different things:

| Setting | Where | What it fixes |
| --- | --- | --- |
| **Keep Order** | input of [Geometry](geometry.md) | The order in which the parts **leave the component**, and so the order of the outputs: branch 0 is your first part. Off, a flat list of curves is sorted from large to small. It does not tell the solver what to place first. |
| **Input Order** | option of OpenNest2, input of OpenNest1 | The order in which the solver **places** the parts. It follows the order you supplied, with Keep Order on or off. |

Switch both on if you want to place parts in order and also read the results in that order.

### Example: twelve numbered parts

- [⬇ order_of_parts.ghx](files/opennest2/order_of_parts.ghx) (Grasshopper 1)

Every part has its number cut out, so you can follow it. The parts are one flat list of curves, number 1 first, with
**Keep Order** on. The file nests them three times: OpenNest2 with Input Order off, OpenNest2 with Input Order on, and
OpenNest1 with Input Order on. Set one **Run** toggle to true at a time.

<figure class="shot" markdown>
[![Rhino with numbered parts on two sheets and the definition in Grasshopper 1](img/sheets_and_clearance/order_workspace.webp)](img/sheets_and_clearance/order_workspace.webp){ target=_blank }
<figcaption markdown>The whole workspace: the first of the three nests in Rhino, the definition in Grasshopper. Click a picture to see it in full size.</figcaption>
</figure>

<figure class="shot" markdown>
[![Grasshopper 1 definition with three solvers for the same parts](img/sheets_and_clearance/order_of_parts_canvas.webp)](img/sheets_and_clearance/order_of_parts_canvas.webp){ target=_blank }
<figcaption markdown>The three nests in one definition. The options of both OpenNest2 components are open; only **Input Order**, the last row, differs.</figcaption>
</figure>

<figure class="shot" markdown>
[![Twelve numbered parts on two sheets](img/sheets_and_clearance/order_off_rhino.webp)](img/sheets_and_clearance/order_off_rhino.webp){ target=_blank }
<figcaption markdown>**Input Order** off: the solver starts with the large parts and needs two sheets.</figcaption>
</figure>

<figure class="shot" markdown>
[![Twelve numbered parts on three sheets](img/sheets_and_clearance/order_on_rhino.webp)](img/sheets_and_clearance/order_on_rhino.webp){ target=_blank }
<figcaption markdown>**Input Order** on: parts 1, 2, 3 and so on are placed one after another. Here that takes three sheets. A later part may still fill a gap on an earlier sheet.</figcaption>
</figure>

## Clearance

There are two offsets, and both are applied before the solver runs:

| Input | Effect |
| --- | --- |
| **Offset** on Geometry | Each part grows by this value and its holes shrink by it. Two parts therefore end up at least **2 x Offset** apart. |
| **Offset** on Sheets | The usable area shrinks by this value on every side, and sheet holes grow by it. |

A part grown by its own offset also stays away from the sheet edge. The real distance to the edge is
**Geometry Offset + Sheets Offset**.

--8<-- "clearance.html"

<figure class="shot" markdown>
[![Parts nested on two sheets with gaps between them](img/opennest2/gh2_opennest2_rhino.webp)](img/opennest2/gh2_opennest2_rhino.webp){ target=_blank }
<figcaption markdown>A real nest with **Offset** 10 on Geometry: every gap between two parts is 20 or more. No offset is set on Sheets, so the parts are 10 from the edge.</figcaption>
</figure>

For a gap `G` between parts and a distance `E` to the edge, use Geometry Offset = `G / 2` and Sheets Offset = `E - G / 2`.
You always get your original curves back, never the grown ones.

With Offset 0 parts touch. [Cut Lines](cut_lines.md) then cuts the lines they share only once.

[OpenNest1](opennest1.md) has no Geometry and Sheets components in front of it. Its **Spacing** input is the gap itself:
Spacing 10 keeps parts 10 apart and 10 away from the edge.

## Holes in parts

Holes in parts can receive smaller parts. Set **Element Holes** on the solver:

- **Off:** holes stay empty.
- **Fill:** small parts may go into holes. The default.
- **Fill First** (OpenNestCollision only): holes are filled before the main nest.

--8<-- "element_holes.html"

A hole only counts if it belongs to the part: put the outline and its holes in one data-tree branch, or use a trimmed
surface. Holes in *sheets* are always kept free.

## Rotation

The solver's **Rotations** option sets how many angles are tried for all parts. It does not forbid other angles: the
solvers may also line up long edges or turn a part freely.

To limit parts, for example because of the grain direction, use the **Rotations** input on Geometry: `1` keeps a part as
drawn, `2` allows 0 and 180 degrees, `4` allows quarter turns, `0` uses the solver's setting.

One group can have a limit while another one turns freely: see
[Rotation limits per group](geometry_srf.md#rotation-limits-per-group) for a picture and an example file.

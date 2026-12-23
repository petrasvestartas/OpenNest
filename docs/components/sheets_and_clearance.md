# Sheets, clearance and holes

How the solvers use sheets, gaps, batches and holes. All figures are real results.

## How many sheets

**Copies** on [Sheets](sheets.md) is the *total* number. If the parts do not fit:

| Solver | Left-over parts |
| --- | --- |
| [OpenNest2](opennest2.md) | stay where you drew them, **Sheet Id** `-1` |
| [OpenNestCollision](opennest_collision.md), [OpenNestConstructive](opennest_constructive.md) | lie to the right of the sheets, **Sheet Id** `-1` |
| [OpenNest1](opennest1.md), [Rhino command](../rhino/index.md) | get more sheets |

Sheets may have any shape and holes. Only OpenNestConstructive needs equal upright rectangles.

### Sheet numbers

**Sheet Font** is a font name without spaces, then the text size, for example `MecSoft_Font-1 -1`. Above 0 = number at the top right corner, below 0 = in the largest free circle, 0 = none.

## Clearance

| Input | Effect |
| --- | --- |
| **Offset** on Geometry | Gap between two parts = **2 x Offset** |
| **Offset** on Sheets | Distance to the edge = **Geometry Offset + Sheets Offset** |
| **Spacing** on [OpenNest1](opennest1.md) | The gap itself, also to the edge |

--8<-- "clearance.html"

For a gap `G` and an edge distance `E`: Geometry `G / 2`, Sheets `E - G / 2`. With 0 parts touch, and [Cut Lines](cut_lines.md) cuts shared lines once.

## Input order

**Input Order** is an option of [OpenNest1](opennest1.md), [OpenNest2](opennest2.md) and the [Rhino command](../rhino/index.md) (NFP engine). On = parts are placed in your order; later parts may still fill gaps on earlier sheets. More: [Nest in a given order](fixed_order.md).

--8<-- "player_order_of_parts.html"

### Keep Order and Input Order

| Setting | What it fixes |
| --- | --- |
| **Keep Order** on [Geometry](geometry.md) | The order in which parts **come out**: branch 0 is your first part |
| **Input Order** on the solver | The order in which parts are **placed** |

- [⬇ order_of_parts.ghx](files/opennest2/order_of_parts.ghx) (Grasshopper 1)

??? note "Pictures from Rhino"

    <figure class="shot" markdown>
    [![Rhino with numbered parts on two sheets and the definition in Grasshopper 1](img/sheets_and_clearance/order_workspace.webp)](img/sheets_and_clearance/order_workspace.webp){ target=_blank }
    <figcaption markdown>The whole workspace: the first of the three nests in Rhino, the definition in Grasshopper.</figcaption>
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

## Holes in parts

**Element Holes** on the solver: **Off** = holes stay empty, **Fill** = small parts may go in (default), **Fill First** = holes first (OpenNestCollision only).

--8<-- "element_holes.html"

Put an outline and its holes in one branch, or use a trimmed surface.

## Batches

A batch is a set of parts that stays together, for example one order: one Geometry object per branch, option **Batch** on (default).

--8<-- "batch.html"

- Geometry branch 0 uses sheet branch 0, branch 1 uses sheet branch 1. Batches never share a sheet.
- Fewer sheet branches than batches: the last one is copied to the right. To use only the sheets you have, give **every batch its own branch**.
- [Geometry (Surfaces)](geometry_srf.md) makes one object per branch, [Geometry](geometry.md) a single one.
- Grasshopper 2 shows the option but does not use it yet.

## Fit

An option of [OpenNestCollision](opennest_collision.md).

| Choice | Value | Aim |
| --- | --- | --- |
| **All parts (fewest sheets)** | 0 | Sheet after sheet, fast. Default. |
| **One sheet (max fill)** | 1 | One sheet as full as possible, the rest stays outside |
| **All parts (global bin pack)** | 2 | Saves a sheet: equal sheets, at least 500 iterations |
| **All parts (group & fill)** | 3 | When few large parts decide the number of sheets. Any sheets, slower. |

--8<-- "fit_modes.html"

## Rotation

The solver option **Rotations** is a hint: other angles are still possible. A strict limit is **Rotations** on Geometry: see [Rotation limits per group](geometry_srf.md#rotation-limits-per-group).

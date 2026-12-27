# Gaps, sheets and holes

The settings that the solvers share.

## Clearance

For a gap `G` and an edge distance `E`: **Offset** `G / 2` on Geometry, **Offset** `E - G / 2` on Sheets. 0 = parts may touch.

--8<-- "clearance.html"

**Spacing** on [OpenNest1](opennest1.md) is the gap itself, also to the edge.

## Kerf

<figure class="shot" markdown>
[![Drawing of a nest: black parts, the cut in white, the tool path in pink in the middle of the cut](img/kerf_grain/kerf.webp)](img/kerf_grain/kerf.webp){ target=_blank }
<figcaption>Drawing</figcaption>
</figure>

**Kerf** is the full width of the cut, an option of every solver. It keeps that room between the parts, also with **Offset** 0.

- [Cut Lines](cut_lines.md) with the same **Kerf** gives the tool path. The laser software must not compensate a second time: set its kerf offset to 0.
- A larger gap wins: with **Offset** 5 and **Kerf** 3 the gap stays 10.

## Grain

<figure class="shot" markdown>
[![Drawing: four parts as drawn with lines along their grain, and nested with all lines along the sheet](img/kerf_grain/grain.webp)](img/kerf_grain/grain.webp){ target=_blank }
<figcaption>Drawing</figcaption>
</figure>

**Grain** on [Geometry](geometry.md) is the direction of the part as drawn, **Sheet Grain** on [Sheets](sheets.md) that of the sheet. The solver lays them along each other, either way round.

- 0 is a direction too: along X. A part without a grain leaves the input empty.
- **Not Opposite** forbids half turns. It needs more material, most for triangles and L shapes.
- For a part with a grain the **Rotations** option of the solver does not count, its own **Rotations** does.
- Sheets of one nest may differ by 90 degrees only. A part without a grain that may not make quarter turns is then refused; the message names it.
- [Geometry (Solids)](geometry_solids.md) and [Prepare](prepare.md) have no Grain. They lay the long side of a solid along X: their own input **Rotations** 2 keeps it there, for sheets with their grain along X.

## Holes in parts

**Element Holes** on the solver: **Off** = holes stay empty, **Fill** = small parts may go in (default), **Fill First** = holes first (OpenNestCollision only).

--8<-- "element_holes.html"

## Batches

One Geometry object per branch, option **Batch** on (default): every branch gets its own sheets, for example one order each.

--8<-- "batch.html"

- Geometry branch 0 uses sheet branch 0, branch 1 uses sheet branch 1.
- Fewer sheet branches than batches: the last one is copied to the right. To use only the sheets you have, give every batch its own branch.
- [Geometry (Surfaces)](geometry_srf.md) makes one object per branch, [Geometry](geometry.md) a single one, [Geometry (Solids)](geometry_solids.md) one per thickness.

## Fit

An option of [OpenNestCollision](opennest_collision.md).

--8<-- "fit_modes.html"

| Choice | Value | Aim |
| --- | --- | --- |
| **All parts (fewest sheets)** | 0 | Sheet after sheet, fast. Default. |
| **One sheet (max fill)** | 1 | One sheet as full as possible, the rest stays outside |
| **All parts (global bin pack)** | 2 | Saves a sheet: equal sheets, at least 500 iterations |
| **All parts (group & fill)** | 3 | When few large parts decide the number of sheets. Any sheets, slower. |

## How many sheets

Leave **Copies** on [Sheets](sheets.md) empty for as many as needed, or set the *total* number you have. Sheets may have any shape and holes, and are filled in their order, [offcuts](offcuts.md) first.

| Solver | Left-over parts |
| --- | --- |
| [OpenNest2](opennest2.md) | stay where you drew them, **Sheet Id** `-1` |
| [OpenNestCollision](opennest_collision.md), [OpenNestConstructive](opennest_constructive.md) | lie to the right of the sheets, **Sheet Id** `-1` |
| [OpenNest1](opennest1.md), [Rhino command](../rhino/index.md) | get more sheets; in the command with Collision only when **Fit** is AllParts |

## Sheet numbers

**Sheet Font** is a font name without spaces, then the text size, for example `MecSoft_Font-1 -1`. Above 0 = number at the top right corner, below 0 = in the largest free circle, 0 = none.

## Input order

Off = the solver chooses. Loose = your order, later parts may fill gaps on earlier sheets. Strict = no later part goes back. See [Nest in a given order](fixed_order.md).

## Rotation

The solver option **Rotations** is a hint: other angles are still possible. A strict limit is **Rotations** on Geometry: see [Rotation limits per group](geometry_srf.md#rotation-limits-per-group).

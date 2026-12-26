# Geometry (Solids)

A model of flat plates becomes a cutting layout: plates lie flat, equal ones are counted, each thickness gets its own sheets.

<figure class="shot" markdown>
[![A reading nook of 34 plates with a number on every plate, and the same plates in black with the same numbers on sheets, one row per thickness](img/geometry_solids/solids_model.webp)](img/geometry_solids/solids_model.webp){ target=_blank }
</figure>

Use it in place of [Geometry](geometry.md), with any solver for sheets. 4.1 is plate 1 of part 4, in the model and on the sheet.

<figure class="shot" markdown>
[![Grasshopper: solids go to Geometry (Solids), then with Sheets to OpenNest2, and to Label](img/geometry_solids/solids_canvas.webp)](img/geometry_solids/solids_canvas.webp){ target=_blank }
</figure>

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Solids** | Geometry | tree | Closed solids, one per plate, as they stand in the model. |
| **Mirror** | Boolean | item | For plates that are equal only when one is turned over. False = two parts. True = copies of one part, some with the back up. _Default: False._ |
| **Tolerance** | Number | item | Plates that differ by less are equal. In model units, 0 = 0.1 mm. _Default: 0._ |
| **Offset** | Number | item | Clearance around every part, in model units; the gap between two parts is twice this. _Default: 0._ |
| **Rotations** | Integer | item | 0 = as set in the solver, 1 = no rotation, 2 = along the grain, 4 = steps of 90 degrees. The long side lies along X. _Default: 0._ |
| **Attributes** | Geometry | tree | Engravings or drill marks at their place in the model, one branch per solid. |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Geometry** | Generic | For the solver, one branch per thickness, thinnest first. |
| **Borders** | Curve | Outline and holes of every part, flat. |
| **Thickness** | Number | Thickness of every branch. |
| **Plates** | Geometry | The solids sorted by part, one item per copy. |
| **Flat** | Transform | Lays every solid flat. Followed by **Transforms** of the solver it lies on its sheet; the inverse leads back into the model. |
| **Left Out** | Geometry | Solids that are no flat plates. The message says why. |
| **Numbers** | Text dot | Only Grasshopper 2: the numbers on the plates in the model. Grasshopper 1 shows them in the preview. |

## Good to know

- **A flat plate** is a closed solid with two parallel faces and holes that go through. Slanted edges are allowed, the larger outline is cut.
- Bent plates, pockets, holes in the edge, open solids and meshes are left out with a message. [Prepare](prepare.md) takes them.
- The [Rhino command](../rhino/index.md) does the same; there parts are numbered from 1, or have the name of their object.

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/geometry_solids/geometry_solids.ghx){ title="geometry_solids.ghx" } [Grasshopper 2](files/examples_gh2/geometry_solids/geometry_solids.ghz){ title="geometry_solids.ghz" }

</div>

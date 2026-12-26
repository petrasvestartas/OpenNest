# Prepare

Solids, meshes, surfaces, blocks and drawings become nesting parts: laid flat, holes and engravings sorted, equal parts counted.

<figure class="shot" markdown>
[![Screenshot of Rhino: a cabinet of seven boards with a red outline and arrow on the side that lies up, and beside it the same boards flat and black, with the grooves as white lines](img/prepare/side_up.webp)](img/prepare/side_up.webp){ target=_blank }
</figure>

Red = the side that lies **up** on the sheet: the one with pockets, else the biggest flat one. You can choose another. The command draws outlines; the black is a hatch.

<figure class="shot" markdown>
[![Grasshopper: the model goes to Prepare, then with Sheets to OpenNest2; the report says what was repaired](img/prepare/prepare_canvas.webp)](img/prepare/prepare_canvas.webp){ target=_blank }
</figure>

## In Rhino

Type `OpenNestPrepare`, pick everything, press Enter twice. The flat parts lie beside the model, on layers `opennest_prepared_...`; the model stays as it is. Then pick them as parts in [`OpenNest`](../rhino/index.md).

| Option | Description |
| --- | --- |
| **SideUp** | Click the face that is to lie up, the same one again = default. The choice is kept with the object, also for the component. |
| **CloseGaps** | As the input below. _Default: 0._ |
| **FaceOnly** | As the input below. _Default: No._ |
| **KeepRedMarks** | Yes = the red outlines and arrows stay in the file. _Default: No._ |
| **KeepNotes** | As the input below. _Default: No._ |

## Drawings

<figure class="shot pair" markdown>
[![Screenshot of Rhino: four outlines of loose lines](img/prepare/drawing_before.webp)](img/prepare/drawing_before.webp){ target=_blank }
[![Screenshot of Rhino: the same with red labels at gaps, a double line, open ends and a crossing, and two repaired parts in black](img/prepare/drawing_after.webp)](img/prepare/drawing_after.webp){ target=_blank }
</figure>

Small gaps are closed and double lines removed. Wide gaps and crossing outlines are only marked: repair those yourself. A paper frame, pointer lines and centre marks are left out; views from the side become parts too, so pick only what you cut.

Set **Model units** in Rhino's DXF import to the unit of the file: Rhino does not read it from the file.

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Geometry** | Geometry | tree | Everything as it is in the model. |
| **Side Up** | Generic | tree | Optional: a face, a point on it or a plane for the side that lies up. |
| **Close Gaps** | Number | item | Ends of lines closer than this are joined. 0 = twice the tolerance of the file, or 1/10000 of the size of the drawing if that is more. _Default: 0._ |
| **Face Only** | Boolean | item | False = outline of the whole body seen from above. True = outline of the flat side alone. _Default: False._ |
| **Offset** | Number | item | Clearance around every part, in model units; the gap between two parts is twice this. _Default: 0._ |
| **Rotations** | Integer | item | 0 = as set in the solver, 1 = no rotation, 2 = along the grain, 4 = steps of 90 degrees. _Default: 0._ |
| **Keep Notes** | Boolean | item | False = paper frame, title block, pointer lines and centre marks of a drawing are left out. True = they are parts and engravings. _Default: False._ |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Geometry** | Generic | For the solver, one branch per thickness, thinnest first. |
| **Report** | Text | What was done and what was left out. |
| **Problems** | Geometry | Branch 0: objects that gave no part. Branch 1: labels at the marked places of drawings. |
| **Borders** | Curve | Outline and holes of every part, flat. |
| **Engravings** | Curve | Pockets, blind holes and lines inside of a part. |
| **Thickness** | Number | Thickness of every branch, 0 for drawings and surfaces. |
| **Objects** | Geometry | The objects sorted by part, one item per copy. |
| **Flat** | Transform | Lays every object flat; the inverse leads back into the model. Empty for bent parts. |

## Good to know

- Left and right parts without pockets count as copies, one of them turned over; the message names them.
- Folded and bent sheets are laid flat by [Unroll](unroll.md), without an allowance for bending.
- A part with pockets on both sides gets the engravings of the upper side only.
- Slanted edges are no engravings. The message names these parts and the largest angle: cut upright they are too large.
- If an edit gives the faces of an object new numbers and you also move it, look at its red side again: it can be another one.

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/prepare/prepare.ghx){ title="prepare.ghx" } [Grasshopper 2](files/examples_gh2/prepare/prepare.ghz){ title="prepare.ghz" }

</div>

# Unroll

Lays surfaces flat: planes, cylinders, cones and any other surface that bends in one direction only. Curves, points and text on them go along.

[![Screenshot of Rhino: three curved timber shells, their flat parts in front as black surfaces](img/unroll/curved_unroll_rhino.webp)](img/unroll/curved_unroll_rhino.webp){ target=_blank }

Joined surfaces stay together where they can lie flat without overlap; the joints come out as **Creases**. A surface that bends in two directions, like a sphere, is refused; one that is up to 1 % off is laid flat with a warning that says how far.

=== "Grasshopper 1"

    [![Grasshopper 1 definition: three joined surfaces go into Unroll, a panel shows the report](img/unroll/curved_unroll_canvas.webp)](img/unroll/curved_unroll_canvas.webp){ target=_blank }

=== "Grasshopper 2"

    [![Grasshopper 2 definition: three joined surfaces go into Unroll, a panel shows the report](img/unroll/gh2_curved_unroll_canvas.webp)](img/unroll/gh2_curved_unroll_canvas.webp){ target=_blank }

--8<-- "player_unroll.html"

Curves, points and text keep their place on the surface.

[![Screenshot of Rhino: a bent sheet with curves and points on it, beside it the flat sheet with the same curves and points](img/unroll/drawn_unroll_rhino.webp)](img/unroll/drawn_unroll_rhino.webp){ target=_blank }

=== "Grasshopper 1"

    [![Grasshopper 1 definition: a bent sheet, curves and points go into Unroll](img/unroll/drawn_unroll_canvas.webp)](img/unroll/drawn_unroll_canvas.webp){ target=_blank }

=== "Grasshopper 2"

    [![Grasshopper 2 definition: a bent sheet, curves and points go into Unroll](img/unroll/gh2_drawn_unroll_canvas.webp)](img/unroll/gh2_drawn_unroll_canvas.webp){ target=_blank }

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Mesh or Brep** (M or B) | Generic | item | Surface, joined surfaces or mesh to unroll. Several: their flat parts lie in one row; every curve, point and text goes with the one it lies on. |
| **Curves** (C) | Curve | list | Curves on it |
| **Points** (P) | Point | list | Points on it. What does not lie on the surface is laid flat where the surface is nearest, with a warning that says how far off it is. |
| **Text** (TXT) | Text | list | Labels |
| **Text point** (TP) | Point | list | Place of each label |
| **Tolerance** (T) | Number | item | Length the flat outlines may be off, in model units. A larger value gives outlines with fewer points. 0 or empty = tolerance of the Rhino file, but not below a millionth of the size of the model. _Default: 0._ |
| **Separate** (S) | Boolean | item | True: every face becomes a flat part of its own. _Default: False._ |
| **Rulings** (R) | Integer | item | Number of straight lines of the surface drawn on every curved face, for bending. 0 or empty = none. _Default: 0._ |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Brep** (B) | Brep | The flat parts, in a row along x |
| **Curves** (C) | Curve | Flat curves in the order given; lines stay lines, arcs on flat faces stay arcs. A curve comes in several pieces only where the faces below it parted |
| **Points** (P) | Point | Flat points |
| **TextDotsLocation** (TXT L) | Generic | Places of the labels |
| **TextDots** (TXT) | Generic | Labels |
| **Creases** (Cr) | Curve | Joints between faces that stayed together |
| **Rulings** (R) | Curve | Straight lines of the curved faces |
| **Report** (Rep) | Text | Number of parts, how far length and area are off, and every face that is not exactly developable or could not be laid flat |

## How it works

The flat pattern is computed from the surface itself, not from a mesh of strips: lengths and areas agree with the model to the tolerance, and straight edges stay two points. A solid is unrolled face by face, like any joined surfaces. Files saved with an older version open as before; the new inputs and outputs are at the end.

<div class="files" markdown>

<b>Curved example</b> [Grasshopper 1](files/unroll/curved_unroll.ghx){ title="curved_unroll.ghx" } [Grasshopper 2](files/examples_gh2/unroll/curved_unroll.ghz){ title="curved_unroll.ghz" }

<b>Curves and points</b> [Grasshopper 1](files/unroll/drawn_unroll.ghx){ title="drawn_unroll.ghx" } [Grasshopper 2](files/examples_gh2/unroll/drawn_unroll.ghz){ title="drawn_unroll.ghz" }

<b>Example</b> [Grasshopper 1](files/unroll/small_unroll.ghx){ title="small_unroll.ghx" } [Grasshopper 2](files/examples_gh2/unroll/small_unroll.ghz){ title="small_unroll.ghz" }

<b>Larger example</b> [Grasshopper 1](files/unroll/unroll.ghx){ title="unroll.ghx" } [Grasshopper 2](files/examples_gh2/unroll/unroll.ghz){ title="unroll.ghz" }

</div>

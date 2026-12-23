# Unroll

Unrolls bent plates and boxes flat, with the curves, points and text on them.

--8<-- "player_unroll.html"

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Mesh or Brep** (M or B) | Generic | item | What to unroll. It must be developable: bent in one direction only. |
| **Curves** (C) | Curve | list | Curves on it |
| **Points** (P) | Point | list | Points on it |
| **Text** (TXT) | Text | list | Labels |
| **Text point** (TP) | Point | list | Place of each label |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Brep** (B) | Brep | The flat pattern |
| **Curves** (C) | Curve | Flat curves |
| **Points** (P) | Point | Flat points |
| **TextDotsLocation** (TXT L) | Generic | Places of the labels |
| **TextDots** (TXT) | Generic | Labels |

## Example file

- [⬇ unroll.ghx](files/unroll/unroll.ghx) (Grasshopper 1)
- [⬇ unroll.ghz](files/examples_gh2/unroll/unroll.ghz) (Grasshopper 2)

??? note "Pictures from Rhino"

    === "Grasshopper 1"

        <figure class="shot" markdown>
        [![Grasshopper 1 definition with three Unroll examples](img/unroll/unroll_canvas.webp)](img/unroll/unroll_canvas.webp){ target=_blank }
        <figcaption markdown>Three examples in one file: a box, many folded plates that are packed after unrolling, and text that is unrolled with its plate.</figcaption>
        </figure>

        <figure class="shot" markdown>
        [![A box and its flat pattern](img/unroll/unroll_rhino.webp)](img/unroll/unroll_rhino.webp){ target=_blank }
        <figcaption markdown>The box and its flat pattern beside it.</figcaption>
        </figure>

        <figure class="shot" markdown>
        [![Rows of flat plates](img/unroll/unroll_many_rhino.webp)](img/unroll/unroll_many_rhino.webp){ target=_blank }
        <figcaption markdown>The second example: all plates unrolled and laid out with [Pack Objects](pack.md).</figcaption>
        </figure>

    === "Grasshopper 2"

        <figure class="shot" markdown>
        [![Grasshopper 2 definition with three Unroll examples](img/unroll/gh2_unroll_canvas.webp)](img/unroll/gh2_unroll_canvas.webp){ target=_blank }
        <figcaption markdown>The same in Grasshopper 2.</figcaption>
        </figure>

        <figure class="shot" markdown>
        [![A box and its flat pattern](img/unroll/gh2_unroll_rhino.webp)](img/unroll/gh2_unroll_rhino.webp){ target=_blank }
        <figcaption markdown>The box and its flat pattern beside it.</figcaption>
        </figure>

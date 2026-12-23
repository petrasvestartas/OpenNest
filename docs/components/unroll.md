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

## Example files

- [⬇ small_unroll.ghx](files/unroll/small_unroll.ghx) (Grasshopper 1), the example above
- [⬇ small_unroll.ghz](files/examples_gh2/unroll/small_unroll.ghz) (Grasshopper 2), the example above
- [⬇ unroll.ghx](files/unroll/unroll.ghx) (Grasshopper 1), the whole example
- [⬇ unroll.ghz](files/examples_gh2/unroll/unroll.ghz) (Grasshopper 2), the whole example

<figure class="shot" markdown>
[![A box and its flat pattern in Rhino](img/unroll/unroll_rhino.webp)](img/unroll/unroll_rhino.webp){ target=_blank }
<figcaption markdown>The whole example: a box and its flat pattern.</figcaption>
</figure>

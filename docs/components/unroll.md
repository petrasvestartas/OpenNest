# Unroll

Unrolls bent plates and boxes flat, with the curves, points and text on them.

--8<-- "player_unroll.html"

## Inputs { .fold }

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Mesh or Brep** (M or B) | Generic | item | What to unroll. It must be developable: bent in one direction only. |
| **Curves** (C) | Curve | list | Curves on it |
| **Points** (P) | Point | list | Points on it |
| **Text** (TXT) | Text | list | Labels |
| **Text point** (TP) | Point | list | Place of each label |

## Outputs { .fold }

| Parameter | Type | Description |
| --- | --- | --- |
| **Brep** (B) | Brep | The flat pattern |
| **Curves** (C) | Curve | Flat curves |
| **Points** (P) | Point | Flat points |
| **TextDotsLocation** (TXT L) | Generic | Places of the labels |
| **TextDots** (TXT) | Generic | Labels |

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/unroll/small_unroll.ghx){ title="small_unroll.ghx" } [Grasshopper 2](files/examples_gh2/unroll/small_unroll.ghz){ title="small_unroll.ghz" }

<b>Larger example</b> [Grasshopper 1](files/unroll/unroll.ghx){ title="unroll.ghx" } [Grasshopper 2](files/examples_gh2/unroll/unroll.ghz){ title="unroll.ghz" }

</div>

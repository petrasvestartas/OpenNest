# Unroll

Unrolls a developable Brep or mesh to flat, carrying along its curves, points and text.

## Example

**Files to download:**

- [⬇ unroll.ghx](files/unroll/unroll.ghx) (Grasshopper 1)
- [⬇ unroll.ghz](files/examples_gh2/unroll/unroll.ghz) (Grasshopper 2)

=== "Grasshopper 1"

    <figure class="shot" markdown>
    [![Grasshopper 1 definition with three Unroll examples](img/unroll/unroll_canvas.webp)](img/unroll/unroll_canvas.webp){ target=_blank }
    <figcaption markdown>Three examples in one file: a box, many folded plates that are packed after unrolling, and text that is unrolled with its plate. Click a picture to see it in full size.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![A grey box and its flat blue pattern](img/unroll/unroll_rhino.webp)](img/unroll/unroll_rhino.webp){ target=_blank }
    <figcaption markdown>The box (grey) and its flat pattern (blue).</figcaption>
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
    [![A grey box and its flat blue pattern](img/unroll/gh2_unroll_rhino.webp)](img/unroll/gh2_unroll_rhino.webp){ target=_blank }
    <figcaption markdown>The box (grey) and its flat pattern (blue).</figcaption>
    </figure>

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Mesh or Brep** (M or B) | Generic | item | Mesh or Brep to unroll. |
| **Curves** (C) | Curve | list | Curves to unroll along with the surface |
| **Points** (P) | Point | list | Points to unroll along with the surface |
| **Text** (TXT) | Text | list | Text labels to unroll along with the surface |
| **Text point** (TP) | Point | list | Anchor points for the text labels |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Brep** (B) | Brep | Unrolled Brep |
| **Curves** (C) | Curve | Unrolled curves |
| **Points** (P) | Point | Unrolled points |
| **TextDotsLocation** (TXT L) | Generic | Unrolled text label locations |
| **TextDots** (TXT) | Generic | Unrolled text labels |

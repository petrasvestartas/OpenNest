# Text

Builds text outlines as curves for laser-cutting or milling.

## Example

**Files to download:**

- [⬇ text.ghx](files/text/text.ghx) (Grasshopper 1)
- [⬇ text.ghz](files/examples_gh2/text/text.ghz) (Grasshopper 2)

=== "Grasshopper 1"

    <figure class="shot" markdown>
    [![Grasshopper 1 definition with Text](img/text/text_canvas.webp)](img/text/text_canvas.webp){ target=_blank }
    <figcaption markdown>A plane, a text and a size go in, curves come out. Click a picture to see it in full size.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![Text as curves](img/text/text_rhino.webp)](img/text/text_rhino.webp){ target=_blank }
    <figcaption markdown>The text as curves, ready to cut or engrave.</figcaption>
    </figure>

=== "Grasshopper 2"

    <figure class="shot" markdown>
    [![Grasshopper 2 definition with Text](img/text/gh2_text_canvas.webp)](img/text/gh2_text_canvas.webp){ target=_blank }
    <figcaption markdown>The same in Grasshopper 2.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![Text as curves](img/text/gh2_text_rhino.webp)](img/text/gh2_text_rhino.webp){ target=_blank }
    <figcaption markdown>The same text in Rhino.</figcaption>
    </figure>

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Location** (L) | Plane | item | Location and orientation of the text |
| **Text** (T) | Text | item | Text to display |
| **Size** (S) | Number | item | Size of the text _Default: 1._ |
| **Font** (F) | Text | item | Font, if nothing is supplied the most optimal is used <br> for bold italic -> FontName True True <br> for bold -> FontName True False |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Curves** (C) | Curve | Text as curves |

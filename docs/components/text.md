# Text

Makes text as curves to cut or engrave.

--8<-- "player_text.html"

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Location** (L) | Plane | item | Position and direction |
| **Text** (T) | Text | item | The text |
| **Size** (S) | Number | item | Height in model units. _Default: 1._ |
| **Font** (F) | Text | item | Name of the font, then bold and italic: `Arial True False`. Empty = a simple built-in line font. |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Curves** (C) | Curve | The text as curves |

## Example file

- [⬇ text.ghx](files/text/text.ghx) (Grasshopper 1)
- [⬇ text.ghz](files/examples_gh2/text/text.ghz) (Grasshopper 2)

??? note "Pictures from Rhino"

    === "Grasshopper 1"

        <figure class="shot" markdown>
        [![Grasshopper 1 definition with Text](img/text/text_canvas.webp)](img/text/text_canvas.webp){ target=_blank }
        <figcaption markdown>A plane, a text and a size go in, curves come out.</figcaption>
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

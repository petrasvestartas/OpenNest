# Text

Makes text as curves to cut or engrave.

--8<-- "player_text.html"

## Inputs { .fold }

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Location** (L) | Plane | item | Position and direction |
| **Text** (T) | Text | item | The text |
| **Size** (S) | Number | item | Height in model units. _Default: 1._ |
| **Font** (F) | Text | item | Name of the font, then bold and italic: `Arial True False`. Empty = a simple built-in line font. |

## Outputs { .fold }

| Parameter | Type | Description |
| --- | --- | --- |
| **Curves** (C) | Curve | The text as curves |

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/text/small_text.ghx){ title="small_text.ghx" } [Grasshopper 2](files/examples_gh2/text/small_text.ghz){ title="small_text.ghz" }

<b>Larger example</b> [Grasshopper 1](files/text/text.ghx){ title="text.ghx" } [Grasshopper 2](files/examples_gh2/text/text.ghz){ title="text.ghz" }

</div>

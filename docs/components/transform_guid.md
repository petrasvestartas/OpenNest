# Transform Object

Moves or turns the Rhino object itself. It keeps its layer, name and colour.

--8<-- "player_transform_object.html"

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Guid** | Generic | item | The Rhino object |
| **Transform** | Transform | item | What to do with it, for example from a solver or Move |
| **Run** | Boolean | item | True = apply it at **every** solution. Use a Button, not a Toggle. |

## Example file

- [⬇ transform_object.3dm](files/transform_guid/transform_object.3dm) (Rhino model)
- [⬇ transform_object.ghx](files/transform_guid/transform_object.ghx) (Grasshopper 1)

??? note "Pictures from Rhino"

    <figure class="shot" markdown>
    [![Grasshopper 1 definition with Transform Object](img/transform_guid/transform_object_canvas.webp)](img/transform_guid/transform_object_canvas.webp){ target=_blank }
    <figcaption markdown>Open the Rhino model first. Move gives the **Transform**, and **ID** is the object to move.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![A plate before and after the move](img/transform_guid/transform_object_rhino.webp)](img/transform_guid/transform_object_rhino.webp){ target=_blank }
    <figcaption markdown>The Rhino object itself has moved up by 10. The lower plate shows where it was.</figcaption>
    </figure>

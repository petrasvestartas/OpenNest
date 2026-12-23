# Transform Object

Moves or turns the Rhino object itself. It keeps its layer, name and colour.

--8<-- "player_transform_object.html"

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Guid** | Generic | item | The Rhino object |
| **Transform** | Transform | item | What to do with it, for example from a solver or Move |
| **Run** | Boolean | item | True = apply it at **every** solution. Use a Button, not a Toggle. |

## Example files

- [⬇ transform_object.3dm](files/transform_guid/transform_object.3dm) (Rhino model, open it first)
- [⬇ transform_object.ghx](files/transform_guid/transform_object.ghx) (Grasshopper 1)
- [⬇ transform_object.ghz](files/examples_gh2/transform_guid/transform_object.ghz) (Grasshopper 2)

<figure class="shot" markdown>
[![A plate before and after the move](img/transform_guid/transform_object_rhino.webp)](img/transform_guid/transform_object_rhino.webp){ target=_blank }
<figcaption markdown>Before and after, in Rhino.</figcaption>
</figure>

# Transform Object

Adds a moved copy of the Rhino object, with its layer, name and colour. The original stays.

--8<-- "player_transform_object.html"

## Inputs { .fold }

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Guid** | Generic | item | The Rhino object |
| **Transform** | Transform | item | What to do with it, for example from a solver or Move |
| **Run** | Boolean | item | True = add the copy. Grasshopper 1 adds one at **every** solution: use a Button, not a Toggle. |

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/transform_guid/transform_object.ghx){ title="transform_object.ghx" } [Grasshopper 2](files/examples_gh2/transform_guid/transform_object.ghz){ title="transform_object.ghz" } [Rhino model](files/transform_guid/transform_object.3dm){ title="transform_object.3dm" }

</div>

# Transform Object

Transforms a referenced Rhino object in place, keeping all of its properties.

## Example

**Files to download:**

- [⬇ transform_object.3dm](files/transform_guid/transform_object.3dm) (Rhino model)
- [⬇ transform_object.ghx](files/transform_guid/transform_object.ghx) (Grasshopper 1)

<figure class="shot" markdown>
[![Grasshopper 1 definition with Transform Object](img/transform_guid/transform_object_canvas.webp)](img/transform_guid/transform_object_canvas.webp){ target=_blank }
<figcaption markdown>Open the Rhino model first. Move gives the **Transform**, and **ID** is the object to move. Click a picture to see it in full size.</figcaption>
</figure>

<figure class="shot" markdown>
[![A plate before and after the move](img/transform_guid/transform_object_rhino.webp)](img/transform_guid/transform_object_rhino.webp){ target=_blank }
<figcaption markdown>The Rhino object itself has moved up by 10. The lower plate shows where it was.</figcaption>
</figure>

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Guid** | Generic | item | Referenced geometry as guid |
| **Transform** | Transform | item | Transformation to apply to the object |
| **Run** | Boolean | item | True applies the transform **every time** the component solves, so use a Button rather than a Toggle |

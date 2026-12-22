# Transform Object

Transforms a referenced Rhino object in place, keeping all of its properties.

## Example

**Files to download:**

- [⬇ transform_object.ghx](files/transform_guid/transform_object.ghx)

![transform_guid — transform_object](img/transform_guid/transform_object.png)

![transform_guid — transform_object_screenshot](img/transform_guid/transform_object_screenshot.png)

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Guid** | Generic | item | Referenced geometry as guid |
| **Transform** | Transform | item | Transformation to apply to the object |
| **Run** | Boolean | item | True applies the transform **every time** the component solves, so use a Button rather than a Toggle |

# Rhino Objects

Reads referenced Rhino objects, with attributes such as text, into planar Breps for nesting.

## Example

**Files to download:**

- [⬇ rhino_objects.3dm](files/rhino_objects/rhino_objects.3dm) (Rhino model)
- [⬇ rhino_objects.ghx](files/rhino_objects/rhino_objects.ghx) (Grasshopper 1)

<figure class="shot" markdown>
[![Grasshopper 1 definition with Rhino Objects](img/rhino_objects/rhino_objects_canvas.webp)](img/rhino_objects/rhino_objects_canvas.webp){ target=_blank }
<figcaption markdown>Open the Rhino model first. The panels show the plates and the objects that belong to each plate. Click a picture to see it in full size.</figcaption>
</figure>

<figure class="shot" markdown>
[![Two plates with their text](img/rhino_objects/rhino_objects_rhino.webp)](img/rhino_objects/rhino_objects_rhino.webp){ target=_blank }
<figcaption markdown>The two plates that the component found (blue and yellow) and the objects that lie on them.</figcaption>
</figure>

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Geometry as guid** (G) | Generic | tree | Referenced geometry as guid (can be mesh, brep, curves in one list) |
| **T** | Number | item | Tolerance for deciding whether an object lies in the plane of a part (model units) _Default: 0.01._ |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Breps** (B) | Brep | Planar Breps |
| **Geometry as guid** (G) | Generic | Referenced geometry as guid (can be mesh, brep, curves in one list) |

# Rhino Objects

Finds planar parts among Rhino objects, and what lies on each.

--8<-- "player_rhino_objects.html"

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Geometry as guid** (G) | Generic | tree | Rhino objects: meshes, breps, curves, text |
| **T** | Number | item | How far an object may lie from the plane of a part (model units). _Default: 0.01._ |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Breps** (B) | Brep | The parts |
| **Geometry as guid** (G) | Generic | The objects of each part, one branch per part |

## Example file

- [⬇ rhino_objects.3dm](files/rhino_objects/rhino_objects.3dm) (Rhino model)
- [⬇ rhino_objects.ghx](files/rhino_objects/rhino_objects.ghx) (Grasshopper 1)

??? note "Pictures from Rhino"

    <figure class="shot" markdown>
    [![Grasshopper 1 definition with Rhino Objects](img/rhino_objects/rhino_objects_canvas.webp)](img/rhino_objects/rhino_objects_canvas.webp){ target=_blank }
    <figcaption markdown>Open the Rhino model first. The panels show the plates and the objects that belong to each plate.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![Two plates with their text](img/rhino_objects/rhino_objects_rhino.webp)](img/rhino_objects/rhino_objects_rhino.webp){ target=_blank }
    <figcaption markdown>The two plates that the component found and the objects that lie on them.</figcaption>
    </figure>

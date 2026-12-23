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

## Example files

- [⬇ rhino_objects.3dm](files/rhino_objects/rhino_objects.3dm) (Rhino model, open it first)
- [⬇ rhino_objects.ghx](files/rhino_objects/rhino_objects.ghx) (Grasshopper 1)
- [⬇ rhino_objects.ghz](files/examples_gh2/rhino_objects/rhino_objects.ghz) (Grasshopper 2)

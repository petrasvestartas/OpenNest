# Rhino Objects

Finds planar parts among Rhino objects, and what lies on each.

--8<-- "player_rhino_objects.html"

## Inputs { .fold }

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Geometry as guid** (G) | Generic | tree | Rhino objects: curves, texts, points, meshes, Breps. Grasshopper 2 also takes them as referenced geometry |
| **T** | Number | item | How far an object may lie from the plane of a part (model units). _Default: 0.01._ |

## Outputs { .fold }

| Parameter | Type | Description |
| --- | --- | --- |
| **Breps** (B) | Brep | The parts |
| **Geometry as guid** (G) | Generic | The ids of the objects on each part, one branch per part |

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/rhino_objects/rhino_objects.ghx){ title="rhino_objects.ghx" } [Grasshopper 2](files/examples_gh2/rhino_objects/rhino_objects.ghz){ title="rhino_objects.ghz" } [Rhino model](files/rhino_objects/rhino_objects.3dm){ title="rhino_objects.3dm" }

</div>

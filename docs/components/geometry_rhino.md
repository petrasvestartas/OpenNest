# Geometry (Rhino)

Builds nesting parts from referenced Rhino objects, separating outlines from attributes (text, curves) and sorting them automatically.

## Example

**Files to download:**

- [⬇ rhino_objects.3dm](files/geometry_rhino/rhino_objects.3dm) (Rhino model)
- [⬇ rhino_objects.ghx](files/geometry_rhino/rhino_objects.ghx) (Grasshopper 1)

<figure class="shot" markdown>
[![Grasshopper 1 definition with Geometry (Rhino)](img/geometry_rhino/rhino_objects_canvas.webp)](img/geometry_rhino/rhino_objects_canvas.webp){ target=_blank }
<figcaption markdown>Open the Rhino model first. **Layer** names the layer of the outlines, **Guid** holds the referenced objects. Click a picture to see it in full size.</figcaption>
</figure>

<figure class="shot" markdown>
[![One closed outline from the Rhino model](img/geometry_rhino/rhino_objects_rhino.webp)](img/geometry_rhino/rhino_objects_rhino.webp){ target=_blank }
<figcaption markdown>The outline that the component found on the layer, ready for a solver. [Merge](merge.md) shows two of these components in a complete nest.</figcaption>
</figure>

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Layer** | Text | item | Name of the Rhino layer that holds the part outlines. The outlines must be curves. Objects on other layers become attributes. |
| **Copies** | Integer | list | Copies per part (each Guid branch is one part): one value for all parts, or one per part. A shorter list repeats (2, 3 = 2, 3, 2, 3, …); empty = 1. |
| **Simplify** | Number | list | One or two values: simplification, then hull.<br>First value: 0 = keep every vertex, curves are sampled finely; above 0 = simplify, curves are divided into pieces of about this length; below 0 = automatic, straight runs are merged.<br>Second value: 1 = replace each part with its convex hull, 0 = off.<br>See [Speed and outline detail](outline_detail.md). _Default: 0, 0._ |
| **Sort** | Number | item | Order of the geometry inside each part: 0 = as supplied, 1 = sorted by containment with open and closed curves separated, any other value = sorted by containment only. _Default: 1._ |
| **Offset** | Number | item | Clearance offset for NESTING only (model units; 0 = OFF, fast).<br>Each part outline grows by this value and its holes shrink by it. The gap between two parts is **twice** this value, because both grow. See [Clearance](sheets_and_clearance.md#clearance).<br>The original curves are what you get back. _Default: 0._ |
| **Rotations** | Integer | list | OPTIONAL per-part rotation limit: one value for all parts, or one per guid branch (a shorter list repeats).<br>Empty / 0 = part inherits the solver's global Rotations setting (default).<br>N > 0 = THIS part may only use N orientations (360/N degree steps).<br>1 = fixed, no rotation (e.g. grain direction).<br>See [Rotation limits per group](geometry_srf.md#rotation-limits-per-group). |
| **Guid** | Generic | tree | Referenced geometry as guid (can be mesh, brep, curves in one list) |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Geometry** | Generic | Assembled nesting geometry to feed the solver |
| **Borders** | Curve | Outline curves grouped per part |
| **BC** | Curve | The original boundary curves of each part |
| **Groups** | Integer | Object group indices per part |
| **All** | Geometry | All referenced geometry grouped per part |

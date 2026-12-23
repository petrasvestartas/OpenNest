# Pack Objects

Lays objects out in a row, orienting each from 3D to 2D with a chosen spacing.

## Example

**Files to download:**

- [⬇ pack_objects.ghx](files/pack/pack_objects.ghx) (Grasshopper 1)
- [⬇ pack_objects.ghz](files/examples_gh2/pack/pack_objects.ghz) (Grasshopper 2)

=== "Grasshopper 1"

    <figure class="shot" markdown>
    [![Grasshopper 1 definition with Pack Objects](img/pack/pack_objects_canvas.webp)](img/pack/pack_objects_canvas.webp){ target=_blank }
    <figcaption markdown>The objects go in with one plane each. Click a picture to see it in full size.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![Coloured panels in rows](img/pack/pack_objects_rhino.webp)](img/pack/pack_objects_rhino.webp){ target=_blank }
    <figcaption markdown>The panels lie flat, one row per branch.</figcaption>
    </figure>

=== "Grasshopper 2"

    <figure class="shot" markdown>
    [![Grasshopper 2 definition with Pack Objects](img/pack/gh2_pack_objects_canvas.webp)](img/pack/gh2_pack_objects_canvas.webp){ target=_blank }
    <figcaption markdown>The same in Grasshopper 2.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![Coloured panels in rows](img/pack/gh2_pack_objects_rhino.webp)](img/pack/gh2_pack_objects_rhino.webp){ target=_blank }
    <figcaption markdown>The same panels in Rhino.</figcaption>
    </figure>

Each data-tree branch becomes one row. Every branch needs as many planes as objects.

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Geo** (G) | Geometry | tree | Objects to pack |
| **Plane** (P) | Plane | tree | Plane of each object, one per object in matching branches; it is laid flat onto XY |
| **X** | Number | item | Gap between neighbours in a row. Negative = fixed step of this length, whatever the size of the objects. _Default: 1._ |
| **Y** | Number | item | Distance from one row to the next, measured start to start. The height of the objects is **not** added, so use a value larger than your tallest object. _Default: 1._ |
| **tolerance** (t) | Number | item | 0 = keep the orientation. Above 0 = try turns in steps of t radians (0.01 or more; 0.0175 is 1 degree) and keep the one with the smallest bounding rectangle, long side along X. _Default: 0._ |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Geo** (G) | Geometry | Packed objects |
| **Transformation** (T) | Transform | Transform applied to each object |

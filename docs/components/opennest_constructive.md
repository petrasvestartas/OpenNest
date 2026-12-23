# OpenNest Constructive

Places parts one after another on identical rectangular sheets and searches over the order and position. Parts only get
the angles you list. Feed it the [Sheets](sheets.md) and [Geometry](geometry.md) components.

!!! warning "Not in the released package yet"
    The releases do not include its native library `nest_constructive`, and without it the component is not shown in the
    OpenNest tab. To use it now, [build OpenNest from source](../developing.md). It is Grasshopper 1 only.

Choose it when parts may only turn to a few fixed angles, or may be mirrored. For other work use
[OpenNest2](opennest2.md) or [OpenNestCollision](opennest_collision.md).

--8<-- "constructive.html"

## Example

**Files to download:**

- [⬇ opennest_constructive_untested.ghx](files/opennest_constructive/opennest_constructive_untested.ghx) (Grasshopper 1)

!!! note "Needs the solver library"
    The file opens in Rhino 9, but nests only with a build of OpenNest that has `nest_constructive`.

<figure class="shot" markdown>
[![Grasshopper 1 definition with Sheets, Geometry and OpenNest Constructive](img/opennest_constructive/opennest_constructive_canvas.webp)](img/opennest_constructive/opennest_constructive_canvas.webp){ target=_blank }
<figcaption markdown>Sheets and Geometry feed the solver, as for the other solvers. **Status** reports the search. Here **Run** is still off. Click a picture to see it in full size.</figcaption>
</figure>

The same engine from code: [C++](../api/cpp/10_constructive.md), [C#](../api/csharp/10_constructive.md).

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Sheets** | Generic | item | From the Sheets component. All sheets must be the same axis-aligned rectangle with the same holes. |
| **Geometry** | Generic | item | From a Geometry component. Holes, copies, offset and per-part rotations are used. |
| **Seconds** | Number | item | Time limit. When it is reached you get the best layout so far, which may miss parts. _Default: 60._ |
| **Angles** | Number | list | Allowed angles in degrees. Empty = every 45 degrees. A part's own **Rotations** value limits them further. |
| **Mirror** | Boolean | item | True lets every part be mirrored. Leave it off if the material has a good side. _Default: false._ |
| **Max Sheets** (Max) | Integer | item | Highest number of sheets to use. _Default: 5._ |
| **Run** | Boolean | item | Starts when it changes from false to true. False or ESC stops the search. After changing an input, switch it off and on again. _Default: false._ |

## Outputs

Part outputs are data trees with the path `{part; copy}`.

| Parameter | Type | Description |
| --- | --- | --- |
| **Sheets** | Curve | Outlines of the sheets that were used, including holes. If Sheets has an Offset, this is the reduced outline. |
| **Borders** | Curve | Placed part outlines, without the offset |
| **Geometry** | Geometry | Placed parts with their attributes |
| **Transforms** | Transform | Transform of each placed copy |
| **Sheet Id** | Integer | Sheet number of each copy, `-1` if it was not placed |
| **Status** | Text | Complete or partial, number of placed parts, sheets and seconds |

## Limits

- Sheets that are not identical rectangles are refused with an error. Irregular offcuts need another solver.
- If an Offset cannot be applied to a part or sheet, the component stops with an error instead of nesting without the gap.
- Unplaced parts are not laid out beside the sheets. Read them from **Sheet Id**.

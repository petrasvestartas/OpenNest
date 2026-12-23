# Label

Writes the number or the name of every part inside the part, clear of holes and edges.

--8<-- "player_label.html"

=== "Grasshopper 1"

    <figure class="shot pair" markdown>
    [![Screenshot of Grasshopper 1: definition with Label](img/label/capture_gh1_canvas.webp)](img/label/capture_gh1_canvas.webp){ target=_blank }
    [![Screenshot of Rhino: the result, baked as black hatches](img/label/capture_gh1_rhino.webp)](img/label/capture_gh1_rhino.webp){ target=_blank }
    </figure>

=== "Grasshopper 2"

    <figure class="shot pair" markdown>
    [![Screenshot of Grasshopper 2: definition with Label](img/label/capture_gh2_canvas.webp)](img/label/capture_gh2_canvas.webp){ target=_blank }
    [![Screenshot of Rhino: the result, baked as black hatches](img/label/capture_gh2_rhino.webp)](img/label/capture_gh2_rhino.webp){ target=_blank }
    </figure>

## Inputs { .fold }

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Geometry** | Generic | tree | The parts you give to the solver: the output of [Geometry](geometry.md). For [OpenNest1](opennest1.md) the same curves or surfaces as in its Geo input. |
| **Transforms** | Transform | tree | The Transforms output of the solver. Empty = labels on the parts as drawn. |
| **Names** | Text | list | One text per part, in the order of your outlines; a shorter list repeats. In a flat list of outlines, holes do not count. Empty = numbers, with several copies also the number of the copy: 12.3. |
| **Size** | Number | item | Text height in model units. Parts with less room get a smaller text. 0 = automatic, about 1/8 of the middle part size. _Default: 0._ |
| **Smallest** | Number | item | Smallest text height in model units. Parts without room for it get no label. 0 = a quarter of Size. _Default: 0._ |
| **Beside** | Boolean | item | For parts that are too small. False = no label, and a remark names them. True = the label in the free space next to the part; look whether it is still on the sheet. _Default: False._ |

## Outputs { .fold }

| Parameter | Type | Description |
| --- | --- | --- |
| **Curves** | Curve | The labels as single-line curves for engraving, one branch per label: {part; copy}. |
| **Text** | Text | The labels as text, one branch per part. |
| **Planes** | Plane | Middle and reading direction of every text, for another font. |
| **Heights** | Number | Height of every text, in model units. |

## Good to know { .fold }

- Without **Names** a label is the number of the part, then of the copy, both from 0.
- The [Rhino command](../rhino/index.md) has the option **Labels**.

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/label/small_label.ghx){ title="small_label.ghx" } [Grasshopper 2](files/examples_gh2/label/small_label.ghz){ title="small_label.ghz" }

<b>Larger example</b> [Grasshopper 1](files/label/label.ghx){ title="label.ghx" } [Grasshopper 2](files/examples_gh2/label/label.ghz){ title="label.ghz" }

</div>

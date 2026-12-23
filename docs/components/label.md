# Label

Writes the number or the name of every part inside the part, clear of holes and edges.

--8<-- "player_label.html"

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Geometry** | Generic | tree | The parts you give to the solver: the output of [Geometry](geometry.md). For [OpenNest1](opennest1.md) the same curves or surfaces as in its Geo input. |
| **Transforms** | Transform | tree | The Transforms output of the solver. Empty = labels on the parts as drawn. |
| **Names** | Text | list | One text per part, in the order of your outlines; a shorter list repeats. In a flat list of outlines, holes do not count. Empty = numbers, with several copies also the number of the copy: 12.3. |
| **Size** | Number | item | Text height in model units. Parts with less room get a smaller text. 0 = automatic, about 1/8 of the middle part size. _Default: 0._ |
| **Smallest** | Number | item | Smallest text height in model units. Parts without room for it get no label. 0 = a quarter of Size. _Default: 0._ |
| **Beside** | Boolean | item | For parts that are too small. False = no label, and a remark names them. True = the label in the free space next to the part; look whether it is still on the sheet. _Default: False._ |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Curves** | Curve | The labels as single-line curves for engraving, one branch per label: {part; copy}. |
| **Text** | Text | The labels as text, one branch per part. |
| **Planes** | Plane | Middle and reading direction of every text, for another font. |
| **Heights** | Number | Height of every text, in model units. |

The [Rhino command](../rhino/index.md) has the option **Labels**.

## Example

**Files to download:**

- [⬇ small_label.ghx](files/label/small_label.ghx) (Grasshopper 1)
- [⬇ small_label.ghz](files/examples_gh2/label/small_label.ghz) (Grasshopper 2)
- Whole example: [label.ghx](files/label/label.ghx), [label.ghz](files/examples_gh2/label/label.ghz)

=== "Grasshopper 1"

    <figure class="shot" markdown>
    [![Grasshopper 1 definition: Sheets and Geometry, OpenNest2, a panel with names and Label](img/label/label_canvas.webp)](img/label/label_canvas.webp){ target=_blank }
    <figcaption markdown>**Geometry** goes to the solver and to Label, **Transforms** from the solver to Label.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![A sheet of black parts, each with its name in white](img/label/label_rhino.webp)](img/label/label_rhino.webp){ target=_blank }
    <figcaption markdown>The result in Rhino.</figcaption>
    </figure>

=== "Grasshopper 2"

    <figure class="shot" markdown>
    [![The same definition in Grasshopper 2](img/label/gh2_label_canvas.webp)](img/label/gh2_label_canvas.webp){ target=_blank }
    <figcaption markdown>Grasshopper 2.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![The result of Grasshopper 2 in Rhino](img/label/gh2_label_rhino.webp)](img/label/gh2_label_rhino.webp){ target=_blank }
    <figcaption markdown>The result in Rhino.</figcaption>
    </figure>

The whole example, round and pointed parts, with names and without. Without names a label is the number of the part, then of the copy, both from 0.

<figure class="shot" markdown>
[![A sheet of black round and pointed parts, each with its name in white](img/label/label_names_rhino.webp)](img/label/label_names_rhino.webp){ target=_blank }
</figure>

<figure class="shot" markdown>
[![The same sheet with part and copy numbers](img/label/label_numbers_rhino.webp)](img/label/label_numbers_rhino.webp){ target=_blank }
</figure>

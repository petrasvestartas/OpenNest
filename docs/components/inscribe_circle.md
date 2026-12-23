# Inscribed Circle

Finds the largest circle that fits inside each closed polyline.

## Example

**Files to download:**

- [⬇ inscribed_circle.ghx](files/inscribe_circle/inscribed_circle.ghx) (Grasshopper 1)
- [⬇ inscribed_circle.ghz](files/examples_gh2/inscribe_circle/inscribed_circle.ghz) (Grasshopper 2)

=== "Grasshopper 1"

    <figure class="shot" markdown>
    [![Grasshopper 1 definition with Inscribed Circle and Text](img/inscribe_circle/inscribed_circle_canvas.webp)](img/inscribe_circle/inscribed_circle_canvas.webp){ target=_blank }
    <figcaption markdown>The centre of the circle is a good place for a label. Click a picture to see it in full size.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![The largest circle in an outline, with a label in it](img/inscribe_circle/inscribed_circle_rhino.webp)](img/inscribe_circle/inscribed_circle_rhino.webp){ target=_blank }
    <figcaption markdown>The largest circle in the outline (red) with a label at its centre.</figcaption>
    </figure>

=== "Grasshopper 2"

    <figure class="shot" markdown>
    [![Grasshopper 2 definition with Inscribed Circle and Text](img/inscribe_circle/gh2_inscribed_circle_canvas.webp)](img/inscribe_circle/gh2_inscribed_circle_canvas.webp){ target=_blank }
    <figcaption markdown>The same in Grasshopper 2.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![The largest circle in an outline, with a label in it](img/inscribe_circle/gh2_inscribed_circle_rhino.webp)](img/inscribe_circle/gh2_inscribed_circle_rhino.webp){ target=_blank }
    <figcaption markdown>The same outline in Rhino.</figcaption>
    </figure>

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Polylines** (P) | Curve | list | Closed polylines to inscribe a circle in; smooth curves must be converted to polylines first |
| **Tolerance** (T) | Number | item | Fineness of the search: higher is finer. The radius is at most 1/T units or 0.1 % of the outline's width too small. _Default: 10._ |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Circle** (C) | Circle | Largest inscribed circle |

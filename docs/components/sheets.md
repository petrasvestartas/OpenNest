# Sheets

Makes the sheets from closed curves. A curve inside another one is a hole and stays empty.

--8<-- "player_sheets.html"

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Polylines** | Curve | tree | Closed curves. Open polylines are closed, other open curves are left out; both give a warning. |
| **Gap** | Number | list | Distance between the sheets in Rhino; one value, or X and Y. _Default: 0.1._ |
| **Rows** | Number | list | Sheets per row; a list sets each row in turn. Empty = one row. |
| **Copies** | Number | item | **Total** number of sheets, not copies of each. Different sheets are repeated in turn. Offcuts are not counted. _Default when unwired: 100._ |
| **Offset** | Number | item | Distance the parts keep from the sheet edge and from its holes (model units). 0 = none. _Default: 0._ |
| **Offcuts** | Curve | tree | Rests of earlier jobs. Each is used once and before the other sheets. Empty = none. See [Offcuts first](offcuts.md). |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Sheets** | Generic | Sheets for a solver |
| **Polylines** | Curve | Outlines of the sheets |

## Example file

- [⬇ small_sheets.ghx](files/sheets/small_sheets.ghx) (Grasshopper 1), the example above
- [⬇ small_sheets.ghz](files/examples_gh2/sheets/small_sheets.ghz) (Grasshopper 2), the example above
- [⬇ sheets.ghx](files/sheets/sheets.ghx) (Grasshopper 1), the whole example

??? note "Pictures from Rhino"

    <figure class="shot" markdown>
    [![Grasshopper 1 definition with Sheets, Geometry and OpenNest2](img/sheets/sheets_canvas.webp)](img/sheets/sheets_canvas.webp){ target=_blank }
    <figcaption markdown>Three outlines with holes go into **Polylines**; **Copies** says how many of each.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![Square parts nested on three irregular sheets with holes](img/sheets/sheets_rhino.webp)](img/sheets/sheets_rhino.webp){ target=_blank }
    <figcaption markdown>Irregular sheets. The solver keeps the parts out of the holes, and **Offset** keeps them away from the edges.</figcaption>
    </figure>

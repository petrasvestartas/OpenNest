# Sheets

Makes the sheets from closed curves. A curve inside another one is a hole and stays empty.

--8<-- "player_sheets.html"

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Polylines** | Curve | tree | Closed curves. Open polylines are closed, other open curves are left out; both give a warning. |
| **Gap** | Number | list | Distance between the sheets in Rhino; one value, or X and Y. _Default: 0.1._ |
| **Rows** | Number | list | Sheets per row; a list sets each row in turn. Empty = one row. |
| **Copies** | Number | item | **Total** number of sheets, not copies of each. Different sheets are repeated in turn. _Default when unwired: 100._ |
| **Offset** | Number | item | Distance the parts keep from the sheet edge and from its holes (model units). 0 = none. _Default: 0._ |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Sheets** | Generic | Sheets for a solver |
| **Polylines** | Curve | Outlines of the sheets |

## Example file

- [⬇ sheets.ghx](files/sheets/sheets.ghx) (Grasshopper 1)

??? note "Pictures from Rhino"

    <figure class="shot" markdown>
    [![Rhino with five irregular nested sheets on the left and the Sheets definition in Grasshopper 1 on the right](img/sheets/workspace.webp)](img/sheets/workspace.webp){ target=_blank }
    <figcaption markdown>The whole workspace: the nested sheets in Rhino, the definition in Grasshopper.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![Grasshopper 1 definition with Sheets, Geometry and OpenNest2](img/sheets/sheets_canvas.webp)](img/sheets/sheets_canvas.webp){ target=_blank }
    <figcaption markdown>Three outlines with holes go into **Polylines**. **Gap**, **Rows**, **Copies** and **Offset** have sliders.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![Square parts nested on five irregular sheets with holes](img/sheets/sheets_rhino.webp)](img/sheets/sheets_rhino.webp){ target=_blank }
    <figcaption markdown>Irregular sheets. The solver keeps the parts out of the holes, and **Offset** keeps them away from the edges.</figcaption>
    </figure>

# Sheets

Makes the sheets from closed curves. A curve inside another one is a hole and stays empty.

--8<-- "player_sheets.html"

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Polylines** | Curve | tree | Closed curves. Open polylines are closed, other open curves are left out; both give a warning. |
| **Gap** | Number | list | Distance between the sheets in Rhino; one value, or X and Y. _Default: 0.1._ |
| **Rows** | Number | list | Sheets per row; a list sets each row in turn. Empty = one row. |
| **Copies** | Number | item | Empty = as many as the parts need; the solver puts copies to the right. A number is a limit, for the material you have: **total** sheets, not copies of each, offcuts not counted. _Default: empty._ |
| **Offset** | Number | item | Distance the parts keep from the sheet edge and from its holes (model units). 0 = none. _Default: 0._ |
| **Offcuts** | Curve | tree | Rests of earlier jobs. Each is used once and before the other sheets. Empty = none. See [Offcuts first](offcuts.md). |
| **Sheet Grain** | Number | item | Direction of the [grain](sheets_and_clearance.md#grain) of the sheets in the drawing, in degrees from X, counter-clockwise. Only counts for parts with a grain. _Default: 0._ |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Sheets** | Generic | Sheets for a solver |
| **Polylines** | Curve | Outlines of the sheets, each once when the number is empty. The solver gives out the sheets it used. |

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/sheets/small_sheets.ghx){ title="small_sheets.ghx" } [Grasshopper 2](files/examples_gh2/sheets/small_sheets.ghz){ title="small_sheets.ghz" }

<b>Larger example</b> [Grasshopper 1](files/sheets/sheets.ghx){ title="sheets.ghx" }

</div>

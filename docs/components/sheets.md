# Sheets

Makes the sheets from closed curves. A curve inside another one is a hole and stays empty.

--8<-- "player_sheets.html"

## Inputs { .fold }

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Polylines** | Curve | tree | Closed curves. Open polylines are closed, other open curves are left out; both give a warning. |
| **Gap** | Number | list | Distance between the sheets in Rhino; one value, or X and Y. _Default: 0.1._ |
| **Rows** | Number | list | Sheets per row; a list sets each row in turn. Empty = one row. |
| **Copies** | Number | item | **Total** number of sheets, not copies of each. Different sheets are repeated in turn. Offcuts are not counted. _Default when unwired: 100._ |
| **Offset** | Number | item | Distance the parts keep from the sheet edge and from its holes (model units). 0 = none. _Default: 0._ |
| **Offcuts** | Curve | tree | Rests of earlier jobs. Each is used once and before the other sheets. Empty = none. See [Offcuts first](offcuts.md). |

## Outputs { .fold }

| Parameter | Type | Description |
| --- | --- | --- |
| **Sheets** | Generic | Sheets for a solver |
| **Polylines** | Curve | Outlines of the sheets |

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/sheets/small_sheets.ghx){ title="small_sheets.ghx" } [Grasshopper 2](files/examples_gh2/sheets/small_sheets.ghz){ title="small_sheets.ghz" }

<b>Larger example</b> [Grasshopper 1](files/sheets/sheets.ghx){ title="sheets.ghx" }

</div>

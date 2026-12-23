# Sheets (Surfaces)

Makes the sheets from planar surfaces. Their holes stay empty.

--8<-- "player_sheets_surfaces.html"

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Surfaces** | Brep | list | Planar surfaces, also with holes and curved edges. |
| **Gap** | Number | list | Distance between the sheets in Rhino; one value, or X and Y. _Default: 0.1._ |
| **Rows** | Number | list | Sheets per row; a list sets each row in turn. Empty = one row. |
| **Count** | Number | list | **Total** number of sheets, not copies of each; only the first value counts. _Default when unwired: 1._ |
| **Offset** | Number | item | Distance the parts keep from the sheet edge and from its holes (model units). 0 = none. _Default: 0._ |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Sheets** | Generic | Sheets for a solver |
| **Polylines** | Curve | Outlines of the sheets |

## Example files

- [⬇ small_sheet_surface.ghx](files/sheets_surfaces/small_sheet_surface.ghx) (Grasshopper 1), the example above
- [⬇ small_sheet_surface.ghz](files/examples_gh2/sheets_surfaces/small_sheet_surface.ghz) (Grasshopper 2), the example above
- [⬇ sheet_surface.ghx](files/sheets_surfaces/sheet_surface.ghx) (Grasshopper 1), the whole example
- [⬇ sheet_surface.ghz](files/examples_gh2/sheets_surfaces/sheet_surface.ghz) (Grasshopper 2), the whole example

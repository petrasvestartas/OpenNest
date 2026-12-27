# Sheets (Surfaces)

Makes the sheets from planar surfaces. Their holes stay empty.

--8<-- "player_sheets_surfaces.html"

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Surfaces** | Brep | list | Planar surfaces, also with holes and curved edges. |
| **Gap** | Number | list | Distance between the sheets in Rhino; one value, or X and Y. _Default: 0.1._ |
| **Rows** | Number | list | Sheets per row; a list sets each row in turn. Empty = one row. |
| **Count** | Number | list | Empty = as many as the parts need; the solver puts copies to the right. A number is a limit, for the material you have: **total** sheets, not copies of each; only the first value counts. _Default: empty._ |
| **Offset** | Number | item | Distance the parts keep from the sheet edge and from its holes (model units). 0 = none. _Default: 0._ |
| **Sheet Grain** | Number | item | Direction of the [grain](sheets_and_clearance.md#grain) of the sheets in the drawing, in degrees from X, counter-clockwise. Only counts for parts with a grain. _Default: 0._ |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Sheets** | Generic | Sheets for a solver |
| **Polylines** | Curve | Outlines of the sheets, each once when the number is empty. The solver gives out the sheets it used. |

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/sheets_surfaces/small_sheet_surface.ghx){ title="small_sheet_surface.ghx" } [Grasshopper 2](files/examples_gh2/sheets_surfaces/small_sheet_surface.ghz){ title="small_sheet_surface.ghz" }

<b>Larger example</b> [Grasshopper 1](files/sheets_surfaces/sheet_surface.ghx){ title="sheet_surface.ghx" } [Grasshopper 2](files/examples_gh2/sheets_surfaces/sheet_surface.ghz){ title="sheet_surface.ghz" }

</div>

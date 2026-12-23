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

## Example file

- [⬇ sheet_surface.ghx](files/sheets_surfaces/sheet_surface.ghx) (Grasshopper 1)
- [⬇ sheet_surface.ghz](files/examples_gh2/sheets_surfaces/sheet_surface.ghz) (Grasshopper 2)

??? note "Pictures from Rhino"

    === "Grasshopper 1"

        <figure class="shot" markdown>
        [![Grasshopper 1 definition with Sheets (Surfaces), Geometry (Surfaces) and OpenNestCollision](img/sheets_surfaces/sheet_surface_canvas.webp)](img/sheets_surfaces/sheet_surface_canvas.webp){ target=_blank }
        <figcaption markdown>Pack Objects lays the sheet surfaces flat, then they go into **Surfaces**.</figcaption>
        </figure>

        <figure class="shot" markdown>
        [![Small parts nested on sheets with holes](img/sheets_surfaces/sheet_surface_rhino.webp)](img/sheets_surfaces/sheet_surface_rhino.webp){ target=_blank }
        <figcaption markdown>The sheets keep the shape and the holes of the surfaces, and parts stay out of the holes.</figcaption>
        </figure>

    === "Grasshopper 2"

        <figure class="shot" markdown>
        [![Grasshopper 2 definition with Sheets (Surfaces) and OpenNest2](img/sheets_surfaces/gh2_sheet_surface_canvas.webp)](img/sheets_surfaces/gh2_sheet_surface_canvas.webp){ target=_blank }
        <figcaption markdown>The Grasshopper 2 example uses OpenNest2.</figcaption>
        </figure>

        <figure class="shot" markdown>
        [![80 parts nested on one sheet](img/sheets_surfaces/gh2_sheet_surface_rhino.webp)](img/sheets_surfaces/gh2_sheet_surface_rhino.webp){ target=_blank }
        <figcaption markdown>The result in Rhino.</figcaption>
        </figure>
